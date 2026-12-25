#include "MidiInput.h"

#include "../launchpad/LaunchpadProtocol.h"
#include "../util/Logger.h"

#include <CoreMIDI/CoreMIDI.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

using namespace std;

namespace {

struct Source {
  MidiSourceInfo info;
  MIDIEndpointRef endpoint = 0;
};

string
displayName(MIDIEndpointRef endpoint) {
  CFStringRef name = nullptr;
  if (MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &name) != noErr || !name) return string();
  char buffer[256] = {};
  const bool ok = CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8);
  CFRelease(name);
  return ok ? string(buffer) : string();
}

vector<Source>
listSources() {
  vector<Source> result;
  const ItemCount count = MIDIGetNumberOfSources();
  for (ItemCount i = 0; i < count; i++) {
    MIDIEndpointRef endpoint = MIDIGetSource(i);
    if (!endpoint) continue;
    auto name = displayName(endpoint);
    if (name.empty()) continue;
    // A Launchpad has a connection of its own.
    if (LaunchpadProtocol::modelFromDeviceName(name)) continue;
    Source source;
    source.endpoint = endpoint;
    source.info.spec = name;
    source.info.label = name;
    result.push_back(std::move(source));
  }
  // Two ports sharing a name could not be told apart on reconnect.
  map<string, int> seen;
  for (auto & source : result) {
    int n = ++seen[source.info.spec];
    if (n > 1) {
      source.info.spec += " (" + to_string(n) + ")";
      source.info.label += " (" + to_string(n) + ")";
    }
  }
  return result;
}

string
signature(const vector<Source> & sources) {
  string result;
  for (auto & source : sources) result += source.info.spec + '\n';
  return result;
}

// MIDI 1.0 channel voice messages as universal packet words: message type 2 in
// the top nibble, then the group, the status byte and the two data bytes.
// Other message types are skipped by their length in words.
unsigned
wordsIn(uint32_t first) {
  switch (first >> 28) {
    case 0x3:
    case 0x4:
    case 0x8:
    case 0x9:
    case 0xA:
      return 2;
    case 0xB:
    case 0xC:
      return 3;
    case 0x5:
    case 0xD:
    case 0xE:
    case 0xF:
      return 4;
    default:
      return 1;
  }
}

class CoreMidiInput : public MidiInput {
 public:
  CoreMidiInput(Logger & logger) {
    if (MIDIClientCreate(CFSTR("synth"), nullptr, nullptr, &client_) != noErr) {
      logger.log("WARNING: MIDI: can't open a Core MIDI client");
      return;
    }
    // The block runs on a thread Core MIDI owns.
    OSStatus s = MIDIInputPortCreateWithProtocol(client_, CFSTR("input"), kMIDIProtocol_1_0, &port_, ^(const MIDIEventList * list, void *) {
      onEvents(*list);
    });
    if (s != noErr) {
      logger.log("WARNING: MIDI: can't open an input port");
      port_ = 0;
      return;
    }
    watcher_ = thread([this] { watch(); });
  }

  ~CoreMidiInput() override {
    {
      lock_guard<mutex> lock(watch_mutex_);
      stopping_ = true;
    }
    watch_wake_.notify_all();
    if (watcher_.joinable()) watcher_.join();
    close();
    if (port_) MIDIPortDispose(port_);
    if (client_) MIDIClientDispose(client_);
  }

  void setSource(const string & spec, Logger & logger) override {
    spec_ = spec;
    close();
    if (spec_.empty()) {
      logger.log("MIDI input: none selected");
      return;
    }
    if (!open(&logger)) logger.log("MIDI input '" + spec_ + "' not found, connecting when it appears");
  }

  vector<MidiEvent> readEvents() override {
    notifier_.clear();
    if (changed_.exchange(false) && !spec_.empty()) {
      // A source that went away and came back is a new endpoint.
      bool present = false;
      for (auto & source : listSources()) present = present || source.info.spec == spec_;
      if (connected_ && !present) close();
      if (!connected_ && present) open(nullptr);
    }
    vector<MidiEvent> result;
    lock_guard<mutex> lock(mutex_);
    result.swap(queue_);
    return result;
  }

  void addTo(WaitSet & waits, WaitSet::Group group) override { waits.add(group, notifier_); }

 private:
  bool open(Logger * logger) {
    if (!port_) return false;
    for (auto & source : listSources()) {
      if (source.info.spec != spec_) continue;
      if (MIDIPortConnectSource(port_, source.endpoint, nullptr) != noErr) {
        if (logger) logger->log("WARNING: Can't connect MIDI input '" + source.info.label + "'");
        return false;
      }
      connected_ = source.endpoint;
      if (logger) logger->log("MIDI input: " + source.info.label);
      return true;
    }
    return false;
  }

  void close() {
    if (!connected_) return;
    MIDIPortDisconnectSource(port_, connected_);
    connected_ = 0;
  }

  void onEvents(const MIDIEventList & list) {
    const MIDIEventPacket * packet = &list.packet[0];
    bool any = false;
    for (UInt32 p = 0; p < list.numPackets; p++) {
      for (UInt32 w = 0; w < packet->wordCount;) {
        const uint32_t word = packet->words[w];
        const unsigned length = wordsIn(word);
        if ((word >> 28) == 0x2) any = push(word) || any;
        w += length;
      }
      packet = MIDIEventPacketNext(packet);
    }
    if (any) notifier_.signal();
  }

  bool push(uint32_t word) {
    const auto status = static_cast<unsigned>((word >> 16) & 0xF0);
    const auto data1 = static_cast<short>((word >> 8) & 0x7F);
    const auto data2 = static_cast<short>(word & 0x7F);
    lock_guard<mutex> lock(mutex_);
    switch (status) {
      case 0x80:
        queue_.push_back(MidiEvent(MidiEvent::NOTE_OFF, data1, 0));
        return true;
      case 0x90:
        // A note-on with no velocity is a release.
        queue_.push_back(data2 == 0 ? MidiEvent(MidiEvent::NOTE_OFF, data1, 0) : MidiEvent(MidiEvent::NOTE_ON, data1, data2));
        return true;
      case 0xA0:
        queue_.push_back(MidiEvent(MidiEvent::NOTE_PRESSURE, data1, data2));
        return true;
      case 0xD0:
        queue_.push_back(MidiEvent(MidiEvent::CHANNEL_PRESSURE, 0, data1));
        return true;
      default:
        return false;
    }
  }

  // Core MIDI's change notices need a run loop on the thread that made the
  // client, which this program does not have, so the list is looked at.
  void watch() {
    string last = signature(listSources());
    unique_lock<mutex> lock(watch_mutex_);
    while (!stopping_) {
      watch_wake_.wait_for(lock, chrono::milliseconds(500), [this] { return stopping_; });
      if (stopping_) break;
      lock.unlock();
      auto now = signature(listSources());
      lock.lock();
      if (now != last) {
        last = std::move(now);
        changed_ = true;
        notifier_.signal();
      }
    }
  }

  Notifier notifier_;
  MIDIClientRef client_ = 0;
  MIDIPortRef port_ = 0;
  MIDIEndpointRef connected_ = 0;
  string spec_;
  mutex mutex_;
  vector<MidiEvent> queue_;
  atomic<bool> changed_{false};
  mutex watch_mutex_;
  condition_variable watch_wake_;
  bool stopping_ = false;
  // Last: it stops before the rest goes.
  thread watcher_;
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
