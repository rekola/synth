#ifndef _MIDIINBOX_H_
#define _MIDIINBOX_H_

#include "MidiPorts.h"
#include "../util/Notifier.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

// How many 32-bit words the universal MIDI packet starting with `first` takes.
unsigned midiPacketWords(uint32_t first);

// A MIDI 1.0 channel voice message in a universal packet (message type 2: the
// group, the status byte, two data bytes). Other kinds, and controls a
// receiver has no use for, give false.
bool parseChannelVoice(uint32_t word, MidiMessage & out);

// What a system's MIDI thread hands to the thread that reads it. Each source
// connected gets a serial, which the system's callback carries instead of a
// pointer: a message from a serial that is not open (it was disconnected, or
// the inbox is closed) is dropped, so a callback that outlives the connection
// reaches nothing that was freed. The callback holds the inbox by shared_ptr.
class MidiInbox {
 public:
  // A connection to `source`; the serial it is named by is never reused.
  uint32_t open(MidiPortAddress source);

  // Ends it: what it had queued and not yet handed over is dropped, and a
  // release is queued for every note that was handed over as pressed and not
  // yet released, so nothing stays held. Unknown serials do nothing.
  void close(uint32_t serial);

  // Nothing is accepted after this.
  void shutdown();

  // From the system's thread: the words of one packet list. Returns whether
  // anything was queued, and raises the notifier then.
  bool push(uint32_t serial, const uint32_t * words, size_t count);
  bool push(uint32_t serial, const MidiMessage & message);

  // On the reading thread; clears the notifier first.
  std::vector<MidiMessage> drain();

  Notifier & notifier() { return notifier_; }

 private:
  void note(uint32_t serial, const MidiMessage & message);

  struct Connection {
    MidiPortAddress source;
    // Notes handed over as pressed, by number.
    std::set<int> held;
  };

  Notifier notifier_;
  std::mutex mutex_;
  std::map<uint32_t, Connection> open_;
  std::vector<std::pair<uint32_t, MidiMessage>> queue_;
  uint32_t next_serial_ = 1;
  bool shut_ = false;
};

// A system-exclusive message (F0 ... F7 optional) as universal MIDI packets,
// two words each: the data in 7-bit packets of up to six bytes, each telling
// whether it starts, continues or ends the message.
std::vector<uint32_t> sysexPackets(const std::vector<uint8_t> & bytes);

// One endpoint of a MIDI system: `id` is what stays when it is unplugged and
// plugged in again (what a choice is kept by), `ref` what the system calls it
// this time (which changes when it comes back, with the name and the id the
// same), `name` what to show.
struct MidiEndpoint {
  int64_t id = 0;
  uint64_t ref = 0;
  std::string name;
};

struct MidiEndpointChange {
  enum Kind { ADDED, REMOVED, REPLACED };
  Kind kind = ADDED;
  MidiEndpoint endpoint;
};

// Tells what changed between one look at the endpoints and the next. An
// endpoint whose id is the same but whose ref is not has been replaced:
// whatever was connected to the old one is gone. Two endpoints listed with one
// id count once, the first.
class MidiEndpointTracker {
 public:
  // Removals first, then replacements, then additions, each in the order listed.
  std::vector<MidiEndpointChange> update(const std::vector<MidiEndpoint> & now);
  const std::vector<MidiEndpoint> & current() const { return current_; }
  // Equal for two looks exactly when update() would report nothing.
  static std::string signature(const std::vector<MidiEndpoint> & endpoints);

 private:
  std::vector<MidiEndpoint> current_;
};

// Keeps one chosen endpoint connected through the system's comings and goings,
// whatever its name: it is chosen by id, and a connection is made to a ref, so
// an endpoint that was unplugged and plugged back (a new ref, the same id and
// name) is connected again, never the dead ref. Each connection gets a serial
// from the inbox, so what the system's thread delivers for an earlier one is
// dropped, and what it held pressed is released.
class MidiSourceFollower {
 public:
  // What the platform does with a connection.
  class Link {
   public:
    virtual ~Link() { }
    // Starts delivering the endpoint's messages to the inbox as `serial`.
    virtual bool connect(const MidiEndpoint & endpoint, uint32_t serial) = 0;
    // Stops it. The ref may be dead by now; that is not an error.
    virtual void disconnect(const MidiEndpoint & endpoint) = 0;
  };

  MidiSourceFollower(MidiInbox & inbox, Link & link) : inbox_(inbox), link_(link) { }
  ~MidiSourceFollower() { release(); }

  // Follows the endpoint with this id, or none; the one followed before is let
  // go. Returns whether it is connected.
  bool choose(std::optional<int64_t> id, const std::vector<MidiEndpoint> & now);

  // Looks at the endpoints again. Returns whether the connection changed.
  bool update(const std::vector<MidiEndpoint> & now);

  bool connected() const { return serial_ != 0; }
  std::optional<int64_t> wanted() const { return wanted_; }

 private:
  void release();

  MidiInbox & inbox_;
  Link & link_;
  std::optional<int64_t> wanted_;
  MidiEndpoint connected_;
  uint32_t serial_ = 0;
};

#endif
