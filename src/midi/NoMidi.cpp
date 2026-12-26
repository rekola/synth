#include "MidiInput.h"
#include "MidiPorts.h"

#include "../util/Logger.h"

using namespace std;

// Builds with no MIDI system (no ALSA, no WinMM): no sources, an input that
// never has events, and no port backend, so no Launchpad. Core MIDI supplies
// the sources and the input (CoreMidiInput.cpp) but still no port backend.

#ifndef SYNTH_HAVE_COREMIDI
namespace {

class NoMidiInput : public MidiInput {
 public:
  explicit NoMidiInput(Logger & logger) { logger.log("MIDI: not available in this build"); }
  void setSource(const string &, Logger &) override { }
  vector<MidiEvent> readEvents() override { return {}; }
  void addTo(WaitSet &, WaitSet::Group) override { }
};

} // namespace

vector<MidiSourceInfo>
listMidiSources() {
  return {};
}

unique_ptr<MidiInput>
createMidiInput(Logger & logger) {
  return make_unique<NoMidiInput>(logger);
}

#endif

unique_ptr<MidiPortBackend>
createMidiPortBackend() {
  return nullptr;
}
