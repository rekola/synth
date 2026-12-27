#include "TestFramework.h"

#include "../src/audio/DeviceSettings.h"
#include "../src/audio/OutputRing.h"
#include "../src/midi/MidiInbox.h"
#include "../src/util/CallbackGate.h"

#include <atomic>
#include <set>
#include <thread>

using namespace std;

namespace {

// Writes `count` frames of a counting signal (channel c of frame n is n + c / 10)
// from `*next`.
size_t writeCounting(OutputRing & ring, uint64_t & next, size_t count, size_t channels) {
  vector<vector<float>> planes(channels, vector<float>(count));
  vector<const float *> pointers;
  for (size_t c = 0; c < channels; c++) {
    for (size_t i = 0; i < count; i++) planes[c][i] = static_cast<float>(next + i) + static_cast<float>(c) / 10.0f;
    pointers.push_back(planes[c].data());
  }
  const size_t taken = ring.write(pointers.data(), channels, count);
  next += taken;
  return taken;
}

// Whether `frames` frames from `first` are the counting signal.
bool isCounting(const vector<float> & out, size_t frames, uint64_t first, size_t channels) {
  for (size_t i = 0; i < frames; i++) {
    for (size_t c = 0; c < channels; c++) {
      if (out[i * channels + c] != static_cast<float>(first + i) + static_cast<float>(c) / 10.0f) return false;
    }
  }
  return true;
}

} // namespace

TEST(output_ring_capacity_holds_a_callback_larger_than_the_period) {
  // The period times periods where that is enough: the latency asked for.
  CHECK(OutputRing::capacityFor(256, 2, 256) == 512);
  CHECK(OutputRing::capacityFor(256, 2, 128) == 512);
  // A callback of 1024 frames and a block kept ahead of it: in whole periods.
  CHECK(OutputRing::capacityFor(256, 2, 1024) == 1280);
  CHECK(OutputRing::capacityFor(256, 3, 300) == 768);
  CHECK(OutputRing::capacityFor(0, 0, 0) >= 2);
}

TEST(output_ring_steady_state_with_a_callback_larger_than_the_period_does_not_underrun) {
  const size_t period = 256, callback = 1024, channels = 2;
  OutputRing ring(channels, OutputRing::capacityFor(period, 2, callback));
  uint64_t written = 0, read = 0;
  vector<float> out(callback * channels);
  // The writer keeps the ring full; the device takes 1024 at a time.
  for (int turn = 0; turn < 50; turn++) {
    while (ring.room() >= period) writeCounting(ring, written, period, channels);
    if (ring.queued() < callback) continue;
    ring.render(out.data(), callback);
    CHECK(isCounting(out, callback, read, channels));
    read += callback;
  }
  CHECK(ring.underruns() == 0);
  CHECK(ring.largestRequest() == callback);
}

TEST(output_ring_a_ring_sized_from_the_period_alone_underruns_for_a_larger_callback) {
  const size_t period = 256, callback = 1024;
  OutputRing ring(1, period * 2);
  uint64_t written = 0;
  vector<float> out(callback);
  while (ring.room() >= period) writeCounting(ring, written, period, 1);
  ring.render(out.data(), callback);
  CHECK(ring.underruns() == 1);
}

TEST(output_ring_variable_callback_sizes_keep_order_across_wraparound) {
  const size_t channels = 3;
  OutputRing ring(channels, 700);
  uint64_t written = 0, read = 0;
  const size_t sizes[] = {1, 7, 64, 255, 256, 511, 3, 128, 700};
  vector<float> out(700 * channels);
  for (int round = 0; round < 40; round++) {
    for (size_t size : sizes) {
      writeCounting(ring, written, size * 2 / 3 + 1, channels);
      const size_t take = min(size, ring.queued());
      if (take == 0) continue;
      ring.render(out.data(), take);
      CHECK(isCounting(out, take, read, channels));
      read += take;
    }
  }
  CHECK(read > 700 * 3); // wrapped many times
  CHECK(ring.underruns() == 0);
}

TEST(output_ring_underrun_gives_silence_after_what_there_is_and_counts_once_per_callback) {
  OutputRing ring(2, 512);
  vector<float> out(300 * 2, 9.0f);
  // Before the first block is written, silence is the start.
  ring.render(out.data(), 300);
  CHECK(ring.underruns() == 0);
  for (float v : out) CHECK(v == 0.0f);

  uint64_t next = 0;
  writeCounting(ring, next, 100, 2);
  fill(out.begin(), out.end(), 9.0f);
  ring.render(out.data(), 300);
  CHECK(ring.underruns() == 1);
  CHECK(isCounting(out, 100, 0, 2));
  for (size_t i = 100 * 2; i < out.size(); i++) CHECK(out[i] == 0.0f);
  ring.render(out.data(), 10);
  CHECK(ring.underruns() == 2);
}

TEST(output_ring_write_stops_at_the_room_and_a_missing_plane_is_silence) {
  OutputRing ring(2, 100);
  vector<float> left(150, 1.0f);
  const float * planes[1] = {left.data()};
  CHECK(ring.write(planes, 1, 150) == 100);
  CHECK(ring.room() == 0);
  vector<float> out(20);
  ring.render(out.data(), 10);
  for (size_t i = 0; i < 10; i++) {
    CHECK(out[i * 2] == 1.0f);
    CHECK(out[i * 2 + 1] == 0.0f);
  }
  CHECK(ring.room() == 10);
}

namespace {
struct HookCount {
  int calls = 0;
  static void hook(void * self) { static_cast<HookCount *>(self)->calls++; }
};
} // namespace

TEST(output_ring_tells_the_writer_when_a_block_of_room_is_free) {
  OutputRing ring(1, 512);
  HookCount count;
  ring.setRoomHook(&HookCount::hook, &count, 256);
  uint64_t next = 0;
  writeCounting(ring, next, 512, 1);
  vector<float> out(512);
  ring.render(out.data(), 100);
  CHECK(count.calls == 0);
  ring.render(out.data(), 200);
  CHECK(count.calls == 1);
}

TEST(callback_gate_close_waits_for_a_callback_inside_and_later_ones_are_refused) {
  CallbackGate gate;
  atomic<bool> inside{false}, release{false}, finished{false};
  atomic<int> late_entries{0};
  thread callback([&] {
    CallbackGate::Entry entry(gate);
    inside = true;
    while (!release) this_thread::yield();
    finished = true;
  });
  while (!inside) this_thread::yield();
  thread closer([&] { gate.close(); });
  this_thread::sleep_for(chrono::milliseconds(20));
  // The close has not returned: the callback is still in.
  CHECK(!finished);
  { CallbackGate::Entry late(gate); if (late) late_entries++; }
  release = true;
  closer.join();
  callback.join();
  CHECK(finished);
  CHECK(late_entries == 0);
  CallbackGate::Entry after(gate);
  CHECK(!after);
}

TEST(callback_gate_shutdown_with_an_active_callback_never_reaches_freed_state) {
  for (int round = 0; round < 20; round++) {
    struct State {
      OutputRing ring{2, 512};
      bool alive = true;
    };
    auto state = make_unique<State>();
    CallbackGate gate;
    atomic<bool> stop{false}, freed_seen{false}, started{false};
    atomic<uint64_t> calls{0};
    // The device's thread: renders in a loop as long as it may.
    thread device([&] {
      vector<float> out(256 * 2);
      while (!stop) {
        CallbackGate::Entry entry(gate);
        if (entry) {
          if (!state->alive) freed_seen = true;
          state->ring.render(out.data(), 256);
          calls++;
        }
        started = true;
      }
    });
    while (!started) this_thread::yield();
    this_thread::sleep_for(chrono::microseconds(200));
    gate.close();
    // As a destructor would: what the callback used goes now.
    state->alive = false;
    state.reset();
    stop = true;
    device.join();
    CHECK(!freed_seen);
  }
}

TEST(midi_packets_have_the_length_of_their_message_type) {
  CHECK(midiPacketWords(0x20904060) == 1);
  CHECK(midiPacketWords(0x40000000) == 2);
  CHECK(midiPacketWords(0xB0000000) == 3);
  CHECK(midiPacketWords(0xF0000000) == 4);
}

namespace {
uint32_t channelVoice(uint32_t status, uint32_t a, uint32_t b) { return 0x20000000u | status << 16 | a << 8 | b; }
} // namespace

TEST(midi_inbox_reads_channel_voice_packets_and_skips_the_rest) {
  MidiInbox inbox;
  auto serial = inbox.open({3, 4});
  const uint32_t words[] = {
    channelVoice(0x90, 60, 100), channelVoice(0x80, 60, 0), channelVoice(0x90, 61, 0), channelVoice(0xA0, 62, 20),
    channelVoice(0xD0, 33, 0), channelVoice(0xE0, 1, 2),
    0x40000000, 0, // a packet of another type, two words
    channelVoice(0xB0, 1, 127)};
  CHECK(inbox.push(serial, words, sizeof(words) / sizeof(words[0])));
  auto got = inbox.drain();
  CHECK(got.size() == 6);
  CHECK(got[0].type == MidiMessage::NOTE_ON && got[0].number == 60 && got[0].value == 100);
  CHECK(got[1].type == MidiMessage::NOTE_OFF);
  CHECK(got[2].type == MidiMessage::NOTE_ON && got[2].value == 0); // a release by velocity, for the reader to decode
  CHECK(got[3].type == MidiMessage::KEY_PRESSURE);
  CHECK(got[4].type == MidiMessage::CHANNEL_PRESSURE && got[4].value == 33);
  CHECK(got[5].type == MidiMessage::CONTROL_CHANGE);
  CHECK(got[0].source == (MidiPortAddress{3, 4}));
}

TEST(midi_inbox_drops_what_a_closed_connection_had_queued_and_a_late_callback_adds) {
  MidiInbox inbox;
  auto serial = inbox.open({1, 1});
  const uint32_t on[] = {channelVoice(0x90, 40, 90)};
  inbox.push(serial, on, 1);
  inbox.close(serial);
  // A callback that was already running when the connection was ended.
  CHECK(!inbox.push(serial, on, 1));
  for (auto & m : inbox.drain()) CHECK(m.type == MidiMessage::NOTE_OFF); // nothing but releases
}

TEST(midi_inbox_releases_notes_held_when_the_connection_ends) {
  MidiInbox inbox;
  auto serial = inbox.open({7, 2});
  const uint32_t words[] = {channelVoice(0x90, 40, 90), channelVoice(0x90, 44, 80), channelVoice(0x90, 47, 70), channelVoice(0x80, 44, 0)};
  inbox.push(serial, words, 4);
  inbox.drain(); // the reader has seen them pressed
  inbox.close(serial);
  auto got = inbox.drain();
  CHECK(got.size() == 2);
  set<int> released;
  for (auto & m : got) {
    CHECK(m.type == MidiMessage::NOTE_OFF);
    CHECK(m.source == (MidiPortAddress{7, 2}));
    released.insert(m.number);
  }
  CHECK(released == (set<int>{40, 47}));
  // Closed twice, or never opened: nothing more.
  inbox.close(serial);
  CHECK(inbox.drain().empty());
}

TEST(midi_inbox_serials_are_never_reused_and_shutdown_refuses_everything) {
  MidiInbox inbox;
  auto a = inbox.open({1, 1});
  inbox.close(a);
  auto b = inbox.open({1, 1});
  CHECK(a != b);
  const uint32_t on[] = {channelVoice(0x90, 40, 90)};
  CHECK(!inbox.push(a, on, 1)); // the old connection's callback
  CHECK(inbox.push(b, on, 1));
  inbox.shutdown();
  CHECK(!inbox.push(b, on, 1));
  CHECK(inbox.drain().empty());
}

namespace {

MidiEndpoint endpoint(int64_t id, uint64_t ref, const string & name) { return {id, ref, name}; }

struct FakeLink : MidiSourceFollower::Link {
  vector<MidiEndpoint> connects, disconnects;
  vector<uint32_t> serials;
  bool refuse = false;
  bool connect(const MidiEndpoint & e, uint32_t serial) override {
    if (refuse) return false;
    connects.push_back(e);
    serials.push_back(serial);
    return true;
  }
  void disconnect(const MidiEndpoint & e) override { disconnects.push_back(e); }
};

} // namespace

TEST(midi_follower_connects_by_id_among_devices_with_one_name) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  vector<MidiEndpoint> now = {endpoint(100, 1, "Keys"), endpoint(200, 2, "Keys")};
  CHECK(follower.choose(200, now));
  CHECK(link.connects.size() == 1);
  CHECK(link.connects[0].ref == 2);
  // Enumeration order changes: still the one chosen.
  now = {endpoint(200, 2, "Keys"), endpoint(100, 1, "Keys")};
  CHECK(!follower.update(now));
  CHECK(link.connects.size() == 1 && link.disconnects.empty());
}

TEST(midi_follower_reconnects_an_endpoint_replaced_with_the_same_id_and_name) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  CHECK(follower.choose(5, {endpoint(5, 10, "Piano")}));
  // Unplugged and plugged back within one look: a new ref, nothing else changed.
  CHECK(follower.update({endpoint(5, 11, "Piano")}));
  CHECK(link.disconnects.size() == 1 && link.disconnects[0].ref == 10);
  CHECK(link.connects.size() == 2 && link.connects[1].ref == 11);
  CHECK(follower.connected());
  CHECK(link.serials[0] != link.serials[1]);
}

TEST(midi_follower_ignores_what_the_old_connection_still_delivers_after_a_replacement) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  follower.choose(5, {endpoint(5, 10, "Piano")});
  const uint32_t old_serial = link.serials[0];
  follower.update({endpoint(5, 11, "Piano")});
  const uint32_t on[] = {channelVoice(0x90, 60, 100)};
  CHECK(!inbox.push(old_serial, on, 1));
  CHECK(inbox.push(link.serials[1], on, 1));
}

TEST(midi_follower_rapid_disconnect_and_reconnect_leaves_one_live_connection) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  follower.choose(5, {endpoint(5, 10, "Piano")});
  for (uint64_t ref = 11; ref < 30; ref++) {
    follower.update({}); // gone
    CHECK(!follower.connected());
    follower.update({endpoint(5, ref, "Piano")}); // back as something new
    CHECK(follower.connected());
  }
  CHECK(link.connects.size() == link.disconnects.size() + 1);
  // Only the last serial still delivers.
  const uint32_t on[] = {channelVoice(0x90, 60, 100)};
  for (size_t i = 0; i + 1 < link.serials.size(); i++) CHECK(!inbox.push(link.serials[i], on, 1));
  CHECK(inbox.push(link.serials.back(), on, 1));
}

TEST(midi_follower_releases_held_notes_when_the_device_goes) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  follower.choose(5, {endpoint(5, 10, "Piano")});
  const uint32_t on[] = {channelVoice(0x90, 60, 100)};
  inbox.push(link.serials[0], on, 1);
  inbox.drain();
  follower.update({});
  auto got = inbox.drain();
  CHECK(got.size() == 1 && got[0].type == MidiMessage::NOTE_OFF && got[0].number == 60);
}

TEST(midi_follower_waits_for_a_source_that_is_not_there_and_survives_a_refused_connect) {
  MidiInbox inbox;
  FakeLink link;
  MidiSourceFollower follower(inbox, link);
  CHECK(!follower.choose(9, {endpoint(1, 1, "Other")}));
  CHECK(!follower.connected());
  link.refuse = true;
  CHECK(!follower.update({endpoint(9, 4, "Late")}));
  CHECK(!follower.connected());
  link.refuse = false;
  CHECK(follower.update({endpoint(9, 4, "Late")}));
  CHECK(follower.connected());
  // Choosing nothing lets go.
  CHECK(!follower.choose(nullopt, {endpoint(9, 4, "Late")}));
  CHECK(link.disconnects.size() == 1);
}

TEST(midi_endpoint_tracker_tells_added_removed_and_replaced_apart) {
  MidiEndpointTracker tracker;
  auto first = tracker.update({endpoint(1, 10, "A"), endpoint(2, 20, "B")});
  CHECK(first.size() == 2 && first[0].kind == MidiEndpointChange::ADDED);
  CHECK(tracker.update({endpoint(1, 10, "A"), endpoint(2, 20, "B")}).empty());
  // Same names and ids, one ref differs: replaced.
  auto replaced = tracker.update({endpoint(1, 10, "A"), endpoint(2, 21, "B")});
  CHECK(replaced.size() == 1 && replaced[0].kind == MidiEndpointChange::REPLACED && replaced[0].endpoint.id == 2);
  // Removals first, then additions.
  auto mixed = tracker.update({endpoint(1, 10, "A"), endpoint(3, 30, "C")});
  CHECK(mixed.size() == 2);
  CHECK(mixed[0].kind == MidiEndpointChange::REMOVED && mixed[0].endpoint.id == 2);
  CHECK(mixed[1].kind == MidiEndpointChange::ADDED && mixed[1].endpoint.id == 3);
}

TEST(midi_endpoint_tracker_keeps_identically_named_devices_apart_and_signature_sees_a_new_ref) {
  MidiEndpointTracker tracker;
  tracker.update({endpoint(1, 10, "Launchpad X"), endpoint(2, 20, "Launchpad X")});
  auto changes = tracker.update({endpoint(1, 10, "Launchpad X")});
  CHECK(changes.size() == 1 && changes[0].endpoint.id == 2);
  CHECK(MidiEndpointTracker::signature({endpoint(1, 10, "A")}) != MidiEndpointTracker::signature({endpoint(1, 11, "A")}));
  CHECK(MidiEndpointTracker::signature({endpoint(1, 10, "A")}) == MidiEndpointTracker::signature({endpoint(1, 10, "A")}));
  // Two listed with one id count once.
  MidiEndpointTracker twice;
  CHECK(twice.update({endpoint(1, 10, "A"), endpoint(1, 11, "A")}).size() == 1);
}

TEST(midi_system_exclusive_is_cut_into_seven_bit_packets_that_tell_their_place) {
  auto status = [](uint32_t word) { return (word >> 20) & 0xF; };
  auto count = [](uint32_t word) { return (word >> 16) & 0xF; };
  // F0 and F7 are not part of the data.
  auto one = sysexPackets({0xF0, 1, 2, 3, 0xF7});
  CHECK(one.size() == 2 && status(one[0]) == 0 && count(one[0]) == 3);
  CHECK(one[0] == 0x30030102u && one[1] == 0x03000000u);
  auto six = sysexPackets({0xF0, 1, 2, 3, 4, 5, 6, 0xF7});
  CHECK(six.size() == 2 && status(six[0]) == 0 && count(six[0]) == 6);
  auto seven = sysexPackets({0xF0, 1, 2, 3, 4, 5, 6, 7, 0xF7});
  CHECK(seven.size() == 4 && status(seven[0]) == 1 && count(seven[0]) == 6 && status(seven[2]) == 3 && count(seven[2]) == 1);
  vector<uint8_t> long_message = {0xF0};
  for (uint8_t i = 1; i <= 13; i++) long_message.push_back(i);
  long_message.push_back(0xF7);
  auto thirteen = sysexPackets(long_message);
  CHECK(thirteen.size() == 6 && status(thirteen[0]) == 1 && status(thirteen[2]) == 2 && status(thirteen[4]) == 3 && count(thirteen[4]) == 1);
  // Bytes above 7 bits are cut.
  CHECK((sysexPackets({0xF0, 0xFF, 0xF7})[0] & 0xFFFF) == 0x7F00);
}

TEST(core_midi_source_specs_name_the_id_and_nothing_else) {
  CHECK(coreMidiSpec(-1234) == "coremidi:-1234");
  long long id = 0;
  CHECK(parseCoreMidiSpec("coremidi:42", id) && id == 42);
  CHECK(parseCoreMidiSpec("coremidi:-7", id) && id == -7);
  CHECK(!parseCoreMidiSpec("coremidi:", id));
  CHECK(!parseCoreMidiSpec("coremidi:4x", id));
  CHECK(!parseCoreMidiSpec("Keystation 49", id));
  CHECK(!parseCoreMidiSpec("", id));
}

TEST(core_audio_device_specs_name_the_uid_and_nothing_else) {
  CHECK(coreAudioSpec("AppleUSBAudioEngine:Foo:Bar:1") == "coreaudio:AppleUSBAudioEngine:Foo:Bar:1");
  string uid;
  CHECK(parseCoreAudioSpec("coreaudio:AppleUSBAudioEngine:Foo:Bar:1", uid) && uid == "AppleUSBAudioEngine:Foo:Bar:1");
  CHECK(!parseCoreAudioSpec("coreaudio:", uid));
  CHECK(!parseCoreAudioSpec("pw:node", uid));
  CHECK(!parseCoreAudioSpec("", uid));
}
