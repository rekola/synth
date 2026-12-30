#ifndef _TRACK_H_
#define _TRACK_H_

#include "../ambisonic/SphericalPosition.h"
#include "../ambisonic/SpatialMode.h"
#include "../state/VoiceState.h"

#include "StatefulSongObject.h"
#include "TrackType.h"
#include "SendLevels.h"
#include "NoteCoordinate.h"
#include "ParameterDescriptor.h"
#include "Routing.h"
#include "Tuning.h"
#include "PitchArticulation.h"

#include <span>
#include <string_view>
#include <vector>
#include <memory>
#include <optional>

class Track : public StatefulSongObject {
 public:
  Track(TrackType type) : type_(type) { }

  std::unique_ptr<TrackState> createState(const ChannelConfiguration & config, const SongStructure & structure) const override {
    return std::make_unique<TrackState>(config);
  }

  // The voice-chain counterpart to createState() above - reached only by
  // playNote()'s own default body below, never by createStateTree(). Every
  // leaf instrument (Oscillator/Noise/SoundFontInstrument/
  // GenericInstrument) overrides
  // playNote() itself directly and never reaches this; only Group and the
  // Effect family are genuinely usable both as a persistent track (via
  // createState()/createStateTree()) and inside an instrument definition
  // (via this). Default mirrors
  // createState()'s own plain-passthrough default, which is exactly
  // correct for Group (a plain fan-out wrapper in either role); each
  // Effect subclass overrides this the same way it already overrides
  // createState().
  virtual std::unique_ptr<VoiceState> createVoiceState(const ChannelConfiguration & config) const {
    return std::make_unique<VoiceState>(config);
  }

  // What format this node's children should be constructed with, given the
  // format this node itself was asked to produce. Default: passthrough -
  // matches every node's actual behavior except the few effects (Reverb,
  // Compressor, Distortion) whose DSP genuinely needs real stereo width or
  // is nonlinear; those override this to reduceForEffect(config). Consulted
  // by both createStateTree() and the default playNote() body below, since
  // an effect can be reached either way.
  virtual ChannelConfiguration getChildChannelConfiguration(const ChannelConfiguration & config) const { return config; }

  // The default physical half-width (meters) a track resolves to when its
  // own LeafTrack::extent_ wasn't explicitly authored - see
  // SphericalPosition::extent's own doc comment. Default: delegate to the
  // first child, same "passthrough unless a leaf overrides it" shape as
  // getChildChannelConfiguration() above - covers every wrapper Track
  // (EnvelopeFilter, ResonantFilter, ...) for free, so a
  // real leaf instrument only needs to override this when it actually has
  // a nonzero default (SoundFontInstrument; GenericInstrument forwards to
  // whatever it resolves to). A true leaf with no children (Oscillator,
  // Noise) falls through to 0 - a point source, unless the artist
  // sets an explicit extent on the track.
  virtual float getDefaultExtent() const {
    return getChildren().empty() ? 0.0f : getChildren()[0]->getDefaultExtent();
  }

  // Code-defined automatic legato of the sound. Library definitions may
  // set a policy once, before registration; it is not a song parameter.
  PitchArticulation pitchArticulation() const {
    return articulation_ ? *articulation_ : defaultPitchArticulation();
  }
  void setPitchArticulation(PitchArticulation profile) { articulation_ = profile; }

  // Wrappers forward the sound's default; an arbitrary multi-layer synth
  // without a separate library profile keeps the common default.
  virtual PitchArticulation defaultPitchArticulation() const {
    return getChildren().size() == 1 ? getChildren()[0]->pitchArticulation() : PitchArticulation{};
  }

  // The string a UI should show for this node - never persisted, purely
  // computed on demand, so overriding it can never "touch the document."
  // Default: the node's own getName() (empty if the artist never assigned
  // one) - correct as-is for every node that has no better source to fall
  // back to (a custom instrument assembled directly in the signal graph,
  // e.g. <lowpassFilter name="Bass"><oscillator .../></lowpassFilter> in
  // the song-level instrument pool, has nothing beyond its own name to
  // show). GenericInstrument overrides this to fall back further, to its
  // own from/resolved-instrument data, when name is empty.
  virtual std::string getDisplayName() const { return getName(); }

  std::unique_ptr<TrackState> createStateTree(const ChannelConfiguration & config, const SongStructure & structure) const {
    auto state = createState(config, structure);
    auto child_config = getChildChannelConfiguration(config);
    for (auto & child : getChildren()) {
      state->addChild(child->getInternalId(), child->createStateTree(child_config, structure));
    }
    return state;
  }

  // const: never actually mutates *this - both getInternalId() and
  // createStateTree() are themselves const, this only ever writes into
  // the passed-in parent_state.
  TrackState & getState(TrackState & parent_state, const SongStructure & structure) const {
    auto state = parent_state.getChildByInternalId(getInternalId());
    if (!state) {
      auto new_state = createStateTree(parent_state.getChannelConfiguration(), structure);
      state = new_state.get();
      parent_state.addChild(getInternalId(), std::move(new_state));
    }
    return *state;
  }

  virtual const char * getElementName() const = 0;

  // What takes a source to a parameter from here: an instrument track's own, or
  // those of a pool instrument, which hold on every track that uses it.
  const std::vector<Routing> & getRoutings() const { return routings_; }
  void setRoutings(std::vector<Routing> routings) { routings_ = std::move(routings); }

  // The parameters of this node itself that a routing can move.
  virtual std::span<const ParameterDescriptor> getModulatableParameters() const { return {}; }

  // position: the track's (extent-resolved) position. spatial_mode: the
  // track's, which says how a leaf instrument places the note around it (the
  // note's column, note_coord.getColumn(), picks the slot on the ring). A leaf
  // instrument places the note itself (spatial::placeGeneric(), or its own
  // placement); a wrapper just passes both on.
  // note_coord: per-note coordinate - required, every note has one: its
  // authored (track, row, column), or for a live note a stand-in row - used for
  // the ring slot and for reproducible HashField jitter (the oscillator
  // array's detune/spread, TapeDegradation's per-instance seed, ...). Every
  // override that recurses into children must forward whatever it received.
  virtual std::unique_ptr<VoiceState> playNote(const ChannelConfiguration & config, const SphericalPosition & position, SpatialMode spatial_mode, Tuning tuning, float detune, float velocity, int note_value, const SendLevels & sends, const NoteCoordinate & note_coord) const {
    auto group = createVoiceState(config);
    auto child_config = getChildChannelConfiguration(config);
    for (auto & child : getChildren()) {
      auto voice = child->playNote(child_config, position, spatial_mode, tuning, detune, velocity, note_value, sends, note_coord);
      if (voice.get()) group->addChild(child->getInternalId(), std::move(voice));
    }
    return group;
  }

  TrackType getType() const { return type_; }

  const Track & getChild(int i) const { return *(children_[static_cast<size_t>(i)]); }
  Track & getChild(int i) { return *(children_[static_cast<size_t>(i)]); }
  
  Track & addChild(std::shared_ptr<Track> track) { children_.push_back(std::move(track)); return *(children_.back()); }

  const std::vector<std::shared_ptr<Track> > & getChildren() const { return children_; }

  int getDepth() const {
    int max_depth = 0;
    for (auto & child : getChildren()) {
      auto d = child->getDepth();
      if (d > max_depth) max_depth = d;
    }
    return 1 + max_depth;
  }

  const Track * getChildByInternalId(int id) const {
    if (getInternalId() == id) return this;
    for (auto & child : getChildren()) {
      auto r = child->getChildByInternalId(id);
      if (r) return r;
    }
    return nullptr;
  }

  Track * getChildByInternalId(int id) {
    if (getInternalId() == id) return this;
    for (auto & child : getChildren()) {
      auto r = child->getChildByInternalId(id);
      if (r) return r;
    }
    return nullptr;
  }

  const Track * getChildById(std::string_view id) const {
    if (getId() == id) return this;
    for (auto & child : getChildren()) {
      auto r = child->getChildById(id);
      if (r) return r;
    }
    return nullptr;
  }

  Track * getChildById(std::string_view id) {
    if (getId() == id) return this;
    for (auto & child : getChildren()) {
      auto r = child->getChildById(id);
      if (r) return r;
    }
    return nullptr;
  }

  // Whether the pattern grid shows this track's own heading row/column at
  // full width or shrunk to a single divider (see
  // VisibleTrackInfo::collapsed_/PatternEditor's "+"/"-" heading glyph). A
  // real per-track user toggle (Controller::toggleTrackCollapsed()), not
  // derived from TrackType - but effect tracks still *default* to
  // collapsed (no useful per-track content to show until they grow any),
  // via the default_value passed to loadParameters()'s get<bool>() below,
  // so a song file predating this toggle keeps behaving exactly as it did
  // when every effect track collapsed unconditionally.
  bool isCollapsed() const { return collapsed_; }
  void setCollapsed(bool collapsed) { collapsed_ = collapsed; }

  // A track's send levels (SendLevels.h), linear multipliers stored as
  // "sendMain"/"sendA"/"sendB" in dB. A leaf's feed its voices; the
  // master's are the song's own levels - Send Main the dry mix, Send A/B
  // the shared send bus's two returns - so they default to unity where a
  // leaf's A/B default to off.
  SendLevels getSends() const { return sends_; }
  float getSendMain() const { return sends_.main; }
  void setSendMain(float s) { sends_.main = s; }
  void setSendA(float s) { sends_.a = s; }
  void setSendB(float s) { sends_.b = s; }

  void loadParameters(const ParameterSource & input) override {
    SongObject::loadParameters(input);
    collapsed_ = input.get<bool>("collapsed", defaultCollapsed());
    sends_.main = sendDbToLinear(input.get<float>("sendMain", 0.0f));
    sends_.a = sendDbToLinear(input.get<float>("sendA", defaultSendDb()));
    sends_.b = sendDbToLinear(input.get<float>("sendB", defaultSendDb()));
  }

  void storeParameters(ParameterSource & output) const override {
    SongObject::storeParameters(output);
    output.set("sendMain", sendLinearToDb(sends_.main), 0.0f);
    output.set("sendA", sendLinearToDb(sends_.a), defaultSendDb());
    output.set("sendB", sendLinearToDb(sends_.b), defaultSendDb());
    // Only written when it differs from the type's own default (above) -
    // an untouched song file round-trips with no new "collapsed"
    // attribute at all.
    if (collapsed_ != defaultCollapsed()) output.set("collapsed", collapsed_);
  }

 private:
  // Effect and Master tracks default to collapsed - neither has any
  // per-track content worth showing at full width until the artist
  // actually starts using its one effect-command column (see
  // Track::isCollapsed()'s own comment).
  bool defaultCollapsed() const { return type_ == TrackType::EFFECT || type_ == TrackType::MASTER; }

  TrackType type_;
  std::optional<PitchArticulation> articulation_;
  bool collapsed_ = false;
  float defaultSendDb() const { return type_ == TrackType::MASTER ? 0.0f : -100.0f; }
  SendLevels sends_ = type_ == TrackType::MASTER ? SendLevels{ 1.0f, 1.0f, 1.0f } : SendLevels{};
  std::vector<std::shared_ptr<Track> > children_;
  std::vector<Routing> routings_;
};

#endif
