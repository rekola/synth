#include "MidiPorts.h"

#include "CoreMidiCommon.h"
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

int
uniqueId(MIDIObjectRef object) {
  SInt32 id = 0;
  MIDIObjectGetIntegerProperty(object, kMIDIPropertyUniqueID, &id);
  return static_cast<int>(id);
}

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
      entry.device = uniqueId(device);
      entry.entity = uniqueId(entity);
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

string
signature(const vector<Entry> & entries) {
  string result;
  for (auto & entry : entries) result += to_string(entry.device) + ":" + to_string(entry.entity) + " " + entry.entity_name + "\n";
  return result;
}

// A system-exclusive message as universal packets: the data bytes between F0
// and F7 in 7-bit packets of up to six, each telling whether it starts,
// continues or ends the message.
vector<uint32_t>
sysexPackets(const vector<uint8_t> & bytes) {
  size_t from = 0, to = bytes.size();
  if (from < to && bytes[from] == 0xF0) from++;
  if (from < to && bytes[to - 1] == 0xF7) to--;
  vector<uint32_t> words;
  const size_t total = to - from;
  size_t done = 0;
  do {
    const size_t count = min<size_t>(6, total - done);
    const uint32_t status = total <= 6 ? 0 : done == 0 ? 1 : done + count >= total ? 3 : 2;
    uint8_t b[6] = {};
    for (size_t i = 0; i < count; i++) b[i] = bytes[from + done + i] & 0x7F;
    words.push_back(0x30000000u | status << 20 | static_cast<uint32_t>(count) << 16 | static_cast<uint32_t>(b[0]) << 8 | b[1]);
    words.push_back(static_cast<uint32_t>(b[2]) << 24 | static_cast<uint32_t>(b[3]) << 16 | static_cast<uint32_t>(b[4]) << 8 | b[5]);
    done += count;
  } while (done < total);
  return words;
}

class CoreMidiPorts : public MidiPortBackend {
 public:
  ~CoreMidiPorts() override {
    watcher_.reset();
    while (!connections_.empty()) disconnect(connections_.begin()->first);
    if (input_) MIDIPortDispose(input_);
    if (output_) MIDIPortDispose(output_);
    if (client_) MIDIClientDispose(client_);
  }

  bool open(Logger & logger) override {
    if (MIDIClientCreate(CFSTR("synth"), nullptr, nullptr, &client_) != noErr) {
      logger.log("WARNING: MIDI: can't open a Core MIDI client");
      return false;
    }
    // The block runs on a thread Core MIDI owns; the connection it names
    // outlives the connect (see disconnect()).
    OSStatus s = MIDIInputPortCreateWithProtocol(client_, CFSTR("launchpad input"), kMIDIProtocol_1_0, &input_, ^(const MIDIEventList * list, void * connection) {
      onEvents(*list, static_cast<Connection *>(connection));
    });
    if (s != noErr || MIDIOutputPortCreate(client_, CFSTR("launchpad output"), &output_) != noErr) {
      logger.log("WARNING: MIDI: can't open ports");
      return false;
    }
    refresh();
    watcher_ = make_unique<coremidi::Watcher>(notifier_, [] { return signature(currentEntries()); });
    return true;
  }

  vector<MidiPortInfo> ports() override {
    refresh();
    vector<MidiPortInfo> result;
    for (auto & port : known_) {
      if (!port.present) continue;
      port.announced = true;
      result.push_back(describe(port));
    }
    return result;
  }

  optional<MidiPortInfo> port(MidiPortAddress address) override {
    auto * found = find(address);
    if (!found || !found->present) return nullopt;
    return describe(*found);
  }

  bool connect(MidiPortAddress address) override {
    auto * found = find(address);
    if (!found || !found->present) return false;
    if (connections_.count(address.port)) return true;
    auto connection = make_unique<Connection>();
    connection->owner = this;
    connection->address = address;
    connection->source = found->entry.source;
    connection->destination = found->entry.destination;
    if (MIDIPortConnectSource(input_, connection->source, connection.get()) != noErr) return false;
    connections_[address.port] = std::move(connection);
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
    MIDISendEventList(output_, it->second->destination, list);
  }

  vector<MidiMessage> receive() override {
    notifier_.clear();
    vector<MidiMessage> result;
    if (watcher_ && watcher_->takeChanged()) {
      refresh();
      for (auto & port : known_) {
        const MidiPortAddress address{port.entry.device, port.entry.entity};
        if (port.present && !port.announced) {
          port.announced = true;
          result.push_back({MidiMessage::PORT_ADDED, address, 0, 0});
        } else if (!port.present && port.announced) {
          port.announced = false;
          result.push_back({MidiMessage::PORT_REMOVED, address, 0, 0});
          // The device is gone; let go of the connection to it.
          disconnect(address.port);
        }
      }
    }
    lock_guard<mutex> lock(mutex_);
    result.insert(result.end(), queue_.begin(), queue_.end());
    queue_.clear();
    return result;
  }

  void addTo(WaitSet & waits, WaitSet::Group group) override { waits.add(group, notifier_); }

 private:
  struct Known {
    Entry entry;
    bool present = false;
    // Whether the caller has been told about it, by ports() or an event.
    bool announced = false;
  };

  struct Connection {
    CoreMidiPorts * owner = nullptr;
    MidiPortAddress address;
    MIDIEndpointRef source = 0;
    MIDIEndpointRef destination = 0;
  };

  void disconnect(int port) {
    auto it = connections_.find(port);
    if (it == connections_.end()) return;
    MIDIPortDisconnectSource(input_, it->second->source);
    connections_.erase(it);
  }

  // Updates what is known from the devices Core MIDI lists now.
  void refresh() {
    for (auto & port : known_) port.present = false;
    for (auto & entry : currentEntries()) {
      auto it = find_if(known_.begin(), known_.end(), [&](const Known & k) { return k.entry.entity == entry.entity && k.entry.device == entry.device; });
      if (it == known_.end()) {
        known_.push_back({entry, false, false});
        it = known_.end() - 1;
      }
      it->entry = entry;
      it->present = true;
    }
  }

  Known * find(MidiPortAddress address) {
    for (auto & port : known_) {
      if (port.entry.device == address.client && port.entry.entity == address.port) return &port;
    }
    return nullptr;
  }

  static MidiPortInfo describe(const Known & port) {
    MidiPortInfo info;
    info.address = {port.entry.device, port.entry.entity};
    info.client_name = port.entry.device_name;
    info.port_name = port.entry.entity_name;
    info.is_hardware = true;
    return info;
  }

  void onEvents(const MIDIEventList & list, Connection * connection) {
    const MIDIEventPacket * packet = &list.packet[0];
    bool any = false;
    for (UInt32 p = 0; p < list.numPackets; p++) {
      for (UInt32 w = 0; w < packet->wordCount;) {
        const uint32_t word = packet->words[w];
        // Channel voice messages of MIDI 1.0 only; a Launchpad sends no other.
        if ((word >> 28) == 0x2) any = push(word, connection->address) || any;
        w += coremidi::packetWords(word);
      }
      packet = MIDIEventPacketNext(packet);
    }
    if (any) notifier_.signal();
  }

  bool push(uint32_t word, MidiPortAddress source) {
    MidiMessage out;
    out.source = source;
    const auto status = static_cast<unsigned>((word >> 16) & 0xF0);
    const auto data1 = static_cast<int>((word >> 8) & 0x7F);
    const auto data2 = static_cast<int>(word & 0x7F);
    switch (status) {
      case 0xB0:
        out.type = MidiMessage::CONTROL_CHANGE;
        out.number = data1;
        out.value = data2;
        break;
      case 0xD0:
        out.type = MidiMessage::CHANNEL_PRESSURE;
        out.value = data1;
        break;
      case 0x90:
        out.type = MidiMessage::NOTE_ON;
        out.number = data1;
        out.value = data2;
        break;
      case 0x80:
        out.type = MidiMessage::NOTE_OFF;
        out.number = data1;
        break;
      case 0xA0:
        out.type = MidiMessage::KEY_PRESSURE;
        out.number = data1;
        out.value = data2;
        break;
      default:
        return false;
    }
    lock_guard<mutex> lock(mutex_);
    queue_.push_back(out);
    return true;
  }

  Notifier notifier_;
  MIDIClientRef client_ = 0;
  MIDIPortRef input_ = 0, output_ = 0;
  vector<Known> known_;
  // By the port's entity id: one connection for each port.
  map<int, unique_ptr<Connection>> connections_;
  mutex mutex_;
  vector<MidiMessage> queue_;
  // Last: it stops before the rest goes.
  unique_ptr<coremidi::Watcher> watcher_;
};

} // namespace

unique_ptr<MidiPortBackend>
createMidiPortBackend() {
  return make_unique<CoreMidiPorts>();
}
