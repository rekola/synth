#include "MidiInput.h"

#include "CoreMidiCommon.h"
#include "MidiInbox.h"
#include "../audio/DeviceSettings.h"
#include "../launchpad/LaunchpadProtocol.h"
#include "../util/Logger.h"

#include <map>
#include <memory>

using namespace std;

namespace {

struct Source {
  MidiSourceInfo info;
  MidiEndpoint endpoint;
  MIDIEndpointRef ref = 0;
};

// The sources a person can choose from, each named by the id Core MIDI keeps
// for it (not its name, which two devices of a model share); the label is the
// name, numbered where two are alike.
vector<Source>
listSources() {
  vector<Source> result;
  const ItemCount count = MIDIGetNumberOfSources();
  for (ItemCount i = 0; i < count; i++) {
    MIDIEndpointRef ref = MIDIGetSource(i);
    if (!ref) continue;
    auto name = coremidi::stringProperty(ref, kMIDIPropertyDisplayName);
    if (name.empty()) continue;
    // A Launchpad has a connection of its own.
    if (LaunchpadProtocol::modelFromDeviceName(name)) continue;
    Source source;
    source.ref = ref;
    source.endpoint = {coremidi::uniqueId(ref), static_cast<uint64_t>(ref), name};
    source.info.spec = coreMidiSpec(source.endpoint.id);
    source.info.label = name;
    result.push_back(std::move(source));
  }
  map<string, int> seen;
  for (auto & source : result) {
    int n = ++seen[source.endpoint.name];
    if (n > 1) source.info.label += " (" + to_string(n) + ")";
  }
  return result;
}

vector<MidiEndpoint>
endpointsOf(const vector<Source> & sources) {
  vector<MidiEndpoint> result;
  for (auto & source : sources) result.push_back(source.endpoint);
  return result;
}

class CoreMidiInput : public MidiInput, private MidiSourceFollower::Link {
 public:
  explicit CoreMidiInput(Logger & logger) : inbox_(make_shared<MidiInbox>()), follower_(*inbox_, *this) {
    if (MIDIClientCreate(CFSTR("synth"), nullptr, nullptr, &client_) != noErr) {
      logger.log("WARNING: MIDI: can't open a Core MIDI client");
      return;
    }
    // The block runs on a thread Core MIDI owns, perhaps after this object is
    // gone: it holds the inbox, and names a connection by its serial.
    auto inbox = inbox_;
    OSStatus s = MIDIInputPortCreateWithProtocol(client_, CFSTR("input"), kMIDIProtocol_1_0, &port_, ^(const MIDIEventList * list, void * serial) {
      deliver(*inbox, *list, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(serial)));
    });
    if (s != noErr) {
      logger.log("WARNING: MIDI: can't open an input port");
      port_ = 0;
      return;
    }
    watcher_ = make_unique<coremidi::Watcher>(inbox_->notifier(), [] { return MidiEndpointTracker::signature(endpointsOf(listSources())); });
  }

  ~CoreMidiInput() override {
    watcher_.reset();
    // Disconnect, then dispose the port, which waits for its callbacks.
    follower_.choose(nullopt, {});
    if (port_) MIDIPortDispose(port_);
    if (client_) MIDIClientDispose(client_);
    inbox_->shutdown();
  }

  void setSource(const string & spec, Logger & logger) override {
    long long id = 0;
    if (spec.empty() || !parseCoreMidiSpec(spec, id)) {
      follower_.choose(nullopt, {});
      logger.log(spec.empty() ? "MIDI input: none selected" : "MIDI input '" + spec + "' is not a Core MIDI source");
      return;
    }
    auto sources = listSources();
    if (follower_.choose(id, endpointsOf(sources))) {
      for (auto & source : sources) {
        if (source.endpoint.id == id) logger.log("MIDI input: " + source.info.label);
      }
    } else {
      logger.log("MIDI input '" + spec + "' not found, connecting when it appears");
    }
  }

  vector<MidiEvent> readEvents() override {
    if (watcher_ && watcher_->takeChanged()) follower_.update(endpointsOf(listSources()));
    vector<MidiEvent> result;
    for (auto & message : inbox_->drain()) {
      switch (message.type) {
        case MidiMessage::NOTE_ON:
          result.push_back(MidiEvent(MidiEvent::NOTE_ON, static_cast<short>(message.number), static_cast<short>(message.value)));
          break;
        case MidiMessage::NOTE_OFF:
          result.push_back(MidiEvent(MidiEvent::NOTE_OFF, static_cast<short>(message.number), 0));
          break;
        case MidiMessage::KEY_PRESSURE:
          result.push_back(MidiEvent(MidiEvent::NOTE_PRESSURE, static_cast<short>(message.number), static_cast<short>(message.value)));
          break;
        case MidiMessage::CHANNEL_PRESSURE:
          result.push_back(MidiEvent(MidiEvent::CHANNEL_PRESSURE, 0, static_cast<short>(message.value)));
          break;
        default:
          break;
      }
    }
    return result;
  }

  void addTo(WaitSet & waits, WaitSet::Group group) override { waits.add(group, inbox_->notifier()); }

 private:
  bool connect(const MidiEndpoint & endpoint, uint32_t serial) override {
    return port_ && MIDIPortConnectSource(port_, static_cast<MIDIEndpointRef>(endpoint.ref), reinterpret_cast<void *>(static_cast<uintptr_t>(serial))) == noErr;
  }
  void disconnect(const MidiEndpoint & endpoint) override {
    if (port_) MIDIPortDisconnectSource(port_, static_cast<MIDIEndpointRef>(endpoint.ref));
  }

  static void deliver(MidiInbox & inbox, const MIDIEventList & list, uint32_t serial) {
    const MIDIEventPacket * packet = &list.packet[0];
    for (UInt32 p = 0; p < list.numPackets; p++) {
      inbox.push(serial, packet->words, packet->wordCount);
      packet = MIDIEventPacketNext(packet);
    }
  }

  MIDIClientRef client_ = 0;
  MIDIPortRef port_ = 0;
  shared_ptr<MidiInbox> inbox_;
  MidiSourceFollower follower_;
  // Stops before the inbox's notifier goes.
  unique_ptr<coremidi::Watcher> watcher_;
};

} // namespace

vector<MidiSourceInfo>
listMidiSources() {
  vector<MidiSourceInfo> result;
  for (auto & source : listSources()) result.push_back(source.info);
  return result;
}

unique_ptr<MidiInput>
createMidiInput(Logger & logger) {
  return make_unique<CoreMidiInput>(logger);
}
