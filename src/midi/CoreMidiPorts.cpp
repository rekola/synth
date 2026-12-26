#include "MidiPorts.h"

#include "CoreMidiCommon.h"
#include "MidiInbox.h"
#include "../util/Logger.h"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>

using namespace std;

namespace {

// A port as Core MIDI has it: an entity of a device with a source (what the
// device sends) and a destination (what it receives). Both are named by their
// unique ids, which stay the same when a device is unplugged and back.
struct Entry {
  int device = 0;
  int entity = 0;
  string device_name;
  string entity_name;
  MIDIEndpointRef source = 0;
  MIDIEndpointRef destination = 0;
};

bool
offline(MIDIObjectRef object) {
  SInt32 value = 0;
  return MIDIObjectGetIntegerProperty(object, kMIDIPropertyOffline, &value) == noErr && value != 0;
}

vector<Entry>
currentEntries() {
  vector<Entry> result;
  const ItemCount devices = MIDIGetNumberOfDevices();
  for (ItemCount d = 0; d < devices; d++) {
    MIDIDeviceRef device = MIDIGetDevice(d);
    if (!device || offline(device)) continue;
    const ItemCount entities = MIDIDeviceGetNumberOfEntities(device);
    for (ItemCount e = 0; e < entities; e++) {
      MIDIEntityRef entity = MIDIDeviceGetEntity(device, e);
      if (!entity || MIDIEntityGetNumberOfSources(entity) == 0 || MIDIEntityGetNumberOfDestinations(entity) == 0) continue;
      Entry entry;
      entry.device = static_cast<int>(coremidi::uniqueId(device));
      entry.entity = static_cast<int>(coremidi::uniqueId(entity));
      entry.device_name = coremidi::stringProperty(device, kMIDIPropertyName);
      entry.entity_name = coremidi::stringProperty(entity, kMIDIPropertyName);
      if (entry.entity_name.empty()) entry.entity_name = entry.device_name;
      entry.source = MIDIEntityGetSource(entity, 0);
      entry.destination = MIDIEntityGetDestination(entity, 0);
      result.push_back(std::move(entry));
    }
  }
  return result;
}

// What the tracker compares: the entity's id, and the refs of its two
// endpoints, which change when it is unplugged and plugged back.
MidiEndpoint
endpointOf(const Entry & entry) {
  return {entry.entity, (static_cast<uint64_t>(entry.source) << 32) ^ static_cast<uint64_t>(entry.destination),
          entry.device_name + " " + entry.entity_name};
}

class CoreMidiPorts : public MidiPortBackend {
 public:
  CoreMidiPorts() : inbox_(make_shared<MidiInbox>()) { }

  ~CoreMidiPorts() override {
    watcher_.reset();
    while (!connections_.empty()) disconnect(connections_.begin()->first);
    // Disposing a port waits for its callbacks; the inbox drops what is late.
    if (input_) MIDIPortDispose(input_);
    if (output_) MIDIPortDispose(output_);
    if (client_) MIDIClientDispose(client_);
    inbox_->shutdown();
  }

  bool open(Logger & logger) override {
    if (MIDIClientCreate(CFSTR("synth"), nullptr, nullptr, &client_) != noErr) {
      logger.log("WARNING: MIDI: can't open a Core MIDI client");
      return false;
    }
    // The block runs on a thread Core MIDI owns, perhaps after this object is
    // gone: it holds the inbox and names a connection by its serial.
    auto inbox = inbox_;
    OSStatus s = MIDIInputPortCreateWithProtocol(client_, CFSTR("launchpad input"), kMIDIProtocol_1_0, &input_, ^(const MIDIEventList * list, void * serial) {
      const MIDIEventPacket * packet = &list->packet[0];
      for (UInt32 p = 0; p < list->numPackets; p++) {
        inbox->push(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(serial)), packet->words, packet->wordCount);
        packet = MIDIEventPacketNext(packet);
      }
    });
    if (s != noErr || MIDIOutputPortCreate(client_, CFSTR("launchpad output"), &output_) != noErr) {
      logger.log("WARNING: MIDI: can't open ports");
      return false;
    }
    refresh(true);
    watcher_ = make_unique<coremidi::Watcher>(inbox_->notifier(), [] {
      vector<MidiEndpoint> endpoints;
      for (auto & entry : currentEntries()) endpoints.push_back(endpointOf(entry));
      return MidiEndpointTracker::signature(endpoints);
    });
    return true;
  }

  vector<MidiPortInfo> ports() override {
    refresh(true);
    vector<MidiPortInfo> result;
    for (auto & entry : entries_) result.push_back(describe(entry.second));
    return result;
  }

  optional<MidiPortInfo> port(MidiPortAddress address) override {
    refresh(false);
    auto * found = find(address);
    if (!found) return nullopt;
    return describe(*found);
  }

  bool connect(MidiPortAddress address) override {
    auto * found = find(address);
    if (!found) return false;
    if (connections_.count(address.port)) return true;
    Connection connection;
    connection.serial = inbox_->open(address);
    connection.source = found->source;
    connection.destination = found->destination;
    if (MIDIPortConnectSource(input_, connection.source, reinterpret_cast<void *>(static_cast<uintptr_t>(connection.serial))) != noErr) {
      inbox_->close(connection.serial);
      return false;
    }
    connections_[address.port] = connection;
    return true;
  }

  void disconnect(MidiPortAddress address) override { disconnect(address.port); }

  void sendSysEx(MidiPortAddress address, const vector<uint8_t> & bytes) override {
    auto it = connections_.find(address.port);
    if (it == connections_.end() || bytes.empty()) return;
    const auto words = sysexPackets(bytes);
    // A list holds packets of up to 64 words: cut between whole 2-word packets.
    constexpr size_t kWordsPerPacket = 60;
    vector<uint8_t> storage(sizeof(MIDIEventList) + words.size() * sizeof(uint32_t) + 64 * sizeof(MIDIEventPacket));
    auto * list = reinterpret_cast<MIDIEventList *>(storage.data());
    MIDIEventPacket * packet = MIDIEventListInit(list, kMIDIProtocol_1_0);
    for (size_t at = 0; at < words.size(); at += kWordsPerPacket) {
      const size_t count = min(kWordsPerPacket, words.size() - at);
      packet = MIDIEventListAdd(list, storage.size(), packet, 0, count, words.data() + at);
      // No room: the message is dropped, as a full queue elsewhere would.
      if (!packet) return;
    }
    MIDISendEventList(output_, it->second.destination, list);
  }

  vector<MidiMessage> receive() override {
    // What came before a change is delivered before it.
    vector<MidiMessage> result = inbox_->drain();
    if (watcher_ && watcher_->takeChanged()) refresh(false);
    result.insert(result.end(), pending_.begin(), pending_.end());
    pending_.clear();
    return result;
  }

  void addTo(WaitSet & waits, WaitSet::Group group) override { waits.add(group, inbox_->notifier()); }

 private:
  struct Connection {
    uint32_t serial = 0;
    MIDIEndpointRef source = 0, destination = 0;
  };

  void disconnect(int port) {
    auto it = connections_.find(port);
    if (it == connections_.end()) return;
    MIDIPortDisconnectSource(input_, it->second.source);
    // What it still had queued is dropped and what it held is released.
    inbox_->close(it->second.serial);
    connections_.erase(it);
  }

  // Looks at the devices Core MIDI lists now. An entity that went, or came
  // back as another endpoint (the same id and name), ends its connection and is
  // reported as removed (and added again): whatever the caller holds for the
  // old one is dead. With `listing` the caller reads the full list itself, so
  // an addition is not reported.
  void refresh(bool listing) {
    map<int, Entry> now;
    vector<MidiEndpoint> endpoints;
    for (auto & entry : currentEntries()) {
      endpoints.push_back(endpointOf(entry));
      now[entry.entity] = entry;
    }
    for (auto & change : tracker_.update(endpoints)) {
      const int id = static_cast<int>(change.endpoint.id);
      MidiPortAddress address{0, id};
      auto old = entries_.find(id);
      if (old != entries_.end()) address.client = old->second.device;
      if (change.kind == MidiEndpointChange::ADDED) address.client = now[id].device;
      if (change.kind != MidiEndpointChange::ADDED) {
        disconnect(id);
        pending_.push_back({MidiMessage::PORT_REMOVED, address, 0, 0});
      }
      if (change.kind != MidiEndpointChange::REMOVED) {
        address.client = now[id].device;
        if (!(listing && change.kind == MidiEndpointChange::ADDED)) pending_.push_back({MidiMessage::PORT_ADDED, address, 0, 0});
      }
    }
    entries_ = std::move(now);
  }

  Entry * find(MidiPortAddress address) {
    auto it = entries_.find(address.port);
    return it != entries_.end() && it->second.device == address.client ? &it->second : nullptr;
  }

  static MidiPortInfo describe(const Entry & entry) {
    MidiPortInfo info;
    info.address = {entry.device, entry.entity};
    info.client_name = entry.device_name;
    info.port_name = entry.entity_name;
    info.is_hardware = true;
    return info;
  }

  MIDIClientRef client_ = 0;
  MIDIPortRef input_ = 0, output_ = 0;
  shared_ptr<MidiInbox> inbox_;
  MidiEndpointTracker tracker_;
  map<int, Entry> entries_;
  // By the port's entity id: one connection for each port.
  map<int, Connection> connections_;
  vector<MidiMessage> pending_;
  // Stops before the inbox's notifier goes.
  unique_ptr<coremidi::Watcher> watcher_;
};

} // namespace

unique_ptr<MidiPortBackend>
createMidiPortBackend() {
  return make_unique<CoreMidiPorts>();
}
