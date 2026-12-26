#include "MidiInbox.h"

#include <algorithm>

using namespace std;

unsigned
midiPacketWords(uint32_t first) {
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

bool
parseChannelVoice(uint32_t word, MidiMessage & out) {
  if ((word >> 28) != 0x2) return false;
  const auto status = (word >> 16) & 0xF0;
  const auto data1 = static_cast<int>((word >> 8) & 0x7F);
  const auto data2 = static_cast<int>(word & 0x7F);
  switch (status) {
    case 0x80:
      out.type = MidiMessage::NOTE_OFF;
      out.number = data1;
      out.value = 0;
      return true;
    case 0x90:
      out.type = MidiMessage::NOTE_ON;
      out.number = data1;
      out.value = data2;
      return true;
    case 0xA0:
      out.type = MidiMessage::KEY_PRESSURE;
      out.number = data1;
      out.value = data2;
      return true;
    case 0xB0:
      out.type = MidiMessage::CONTROL_CHANGE;
      out.number = data1;
      out.value = data2;
      return true;
    case 0xD0:
      out.type = MidiMessage::CHANNEL_PRESSURE;
      out.number = 0;
      out.value = data1;
      return true;
    default:
      return false;
  }
}

uint32_t
MidiInbox::open(MidiPortAddress source) {
  lock_guard<mutex> lock(mutex_);
  const uint32_t serial = next_serial_++;
  if (!shut_) open_[serial].source = source;
  return serial;
}

void
MidiInbox::close(uint32_t serial) {
  lock_guard<mutex> lock(mutex_);
  auto it = open_.find(serial);
  if (it == open_.end()) return;
  queue_.erase(remove_if(queue_.begin(), queue_.end(), [&](const auto & entry) { return entry.first == serial; }), queue_.end());
  for (int number : it->second.held) {
    MidiMessage release;
    release.type = MidiMessage::NOTE_OFF;
    release.source = it->second.source;
    release.number = number;
    queue_.emplace_back(0, release);
  }
  open_.erase(it);
  notifier_.signal();
}

void
MidiInbox::shutdown() {
  lock_guard<mutex> lock(mutex_);
  shut_ = true;
  open_.clear();
  queue_.clear();
}

bool
MidiInbox::push(uint32_t serial, const MidiMessage & message) {
  {
    lock_guard<mutex> lock(mutex_);
    auto it = open_.find(serial);
    if (shut_ || it == open_.end()) return false;
    MidiMessage m = message;
    m.source = it->second.source;
    queue_.emplace_back(serial, m);
  }
  notifier_.signal();
  return true;
}

bool
MidiInbox::push(uint32_t serial, const uint32_t * words, size_t count) {
  bool any = false;
  {
    lock_guard<mutex> lock(mutex_);
    auto it = open_.find(serial);
    if (shut_ || it == open_.end()) return false;
    for (size_t w = 0; w < count; w += midiPacketWords(words[w])) {
      MidiMessage m;
      if (!parseChannelVoice(words[w], m)) continue;
      m.source = it->second.source;
      queue_.emplace_back(serial, m);
      any = true;
    }
  }
  if (any) notifier_.signal();
  return any;
}

void
MidiInbox::note(uint32_t serial, const MidiMessage & message) {
  // What the reader has seen decides what is held: called as it takes them.
  auto it = open_.find(serial);
  if (it == open_.end()) return;
  if (message.type == MidiMessage::NOTE_ON && message.value > 0) it->second.held.insert(message.number);
  else if (message.type == MidiMessage::NOTE_OFF || message.type == MidiMessage::NOTE_ON) it->second.held.erase(message.number);
}

vector<MidiMessage>
MidiInbox::drain() {
  notifier_.clear();
  lock_guard<mutex> lock(mutex_);
  vector<MidiMessage> result;
  result.reserve(queue_.size());
  for (auto & entry : queue_) {
    // A release queued by close() is for a connection that is gone: it has no
    // serial to note against.
    if (entry.first != 0) note(entry.first, entry.second);
    result.push_back(entry.second);
  }
  queue_.clear();
  return result;
}

vector<MidiEndpointChange>
MidiEndpointTracker::update(const vector<MidiEndpoint> & listed) {
  vector<MidiEndpoint> now;
  for (auto & endpoint : listed) {
    if (none_of(now.begin(), now.end(), [&](const MidiEndpoint & e) { return e.id == endpoint.id; })) now.push_back(endpoint);
  }
  auto find_in = [](const vector<MidiEndpoint> & list, int64_t id) {
    return find_if(list.begin(), list.end(), [&](const MidiEndpoint & e) { return e.id == id; });
  };
  vector<MidiEndpointChange> removed, replaced, added;
  for (auto & old : current_) {
    if (find_in(now, old.id) == now.end()) removed.push_back({MidiEndpointChange::REMOVED, old});
  }
  for (auto & endpoint : now) {
    auto previous = find_in(current_, endpoint.id);
    if (previous == current_.end()) added.push_back({MidiEndpointChange::ADDED, endpoint});
    else if (previous->ref != endpoint.ref) replaced.push_back({MidiEndpointChange::REPLACED, endpoint});
  }
  current_ = std::move(now);
  vector<MidiEndpointChange> result = std::move(removed);
  result.insert(result.end(), replaced.begin(), replaced.end());
  result.insert(result.end(), added.begin(), added.end());
  return result;
}

string
MidiEndpointTracker::signature(const vector<MidiEndpoint> & endpoints) {
  string result;
  for (auto & endpoint : endpoints) result += to_string(endpoint.id) + ' ' + to_string(endpoint.ref) + ' ' + endpoint.name + '\n';
  return result;
}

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

void
MidiSourceFollower::release() {
  if (!serial_) return;
  link_.disconnect(connected_);
  inbox_.close(serial_);
  serial_ = 0;
}

bool
MidiSourceFollower::choose(optional<int64_t> id, const vector<MidiEndpoint> & now) {
  release();
  wanted_ = id;
  update(now);
  return connected();
}

bool
MidiSourceFollower::update(const vector<MidiEndpoint> & now) {
  const MidiEndpoint * present = nullptr;
  if (wanted_) {
    for (auto & endpoint : now) {
      if (endpoint.id == *wanted_) {
        present = &endpoint;
        break;
      }
    }
  }
  bool changed = false;
  // Gone, or there again as something else.
  if (serial_ && (!present || present->ref != connected_.ref)) {
    release();
    changed = true;
  }
  if (!serial_ && present) {
    const uint32_t serial = inbox_.open({0, 0});
    if (link_.connect(*present, serial)) {
      connected_ = *present;
      serial_ = serial;
      changed = true;
    } else {
      inbox_.close(serial);
    }
  }
  return changed;
}
