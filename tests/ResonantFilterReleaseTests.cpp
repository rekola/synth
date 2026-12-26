#include "TestFramework.h"

#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/ambisonic/MixerType.h"
#include "../src/instruments/InstrumentProvider.h"
#include "../src/model/Song.h"
#include "../src/state/SongState.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace std;

namespace {

// Two seconds of one note, off after half a second, with a long volume release
// so that the filter's can be heard in the tail.
vector<float> noteWithFilterRelease(const string & release) {
  const auto path = (filesystem::temp_directory_path() / "synth_filter_release.xml").string();
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"120\">"
                 << "<instruments><envelope id=\"i1\" release=\"4\"><resonantFilter cutmin=\"200\" cutmax=\"8000\" res=\"0.5\"" << release
                 << "><oscillator type=\"saw\"/></resonantFilter></envelope></instruments>"
                 << "<tracks><track id=\"0\" instrument=\"i1\"/></tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"0\" value=\"C-4\"/><note row=\"4\" value=\"OFF\"/></pattern></arrangement></song>\n";
  InstrumentProvider provider;
  Song song;
  CHECK(song.open(path, provider));
  const ChannelConfiguration config(48000, 1);
  SongState state(config);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  state.initialize(song);
  state.setIsPlaying(true);
  vector<float> out;
  for (int i = 0; i < 750; i++) {
    state.renderBlock(128, song, *mixer);
    auto data = mixer->encode();
    out.insert(out.end(), data.getChannelData(0), data.getChannelData(0) + 128);
  }
  return out;
}

// How much of a stretch of seconds is sample-to-sample movement.
double brightness(const vector<float> & x, double from, double to) {
  double moving = 0.0, total = 1e-20;
  for (auto i = static_cast<size_t>(from * 48000); i + 1 < static_cast<size_t>(to * 48000); i++) {
    moving += double(x[i + 1] - x[i]) * double(x[i + 1] - x[i]);
    total += double(x[i]) * double(x[i]);
  }
  return sqrt(moving / total);
}

} // namespace

TEST(a_filter_envelope_with_a_release_closes_when_the_note_ends) {
  const auto held = noteWithFilterRelease("");
  CHECK(noteWithFilterRelease(" release=\"0\"") == held);
  const auto released = noteWithFilterRelease(" release=\"0.3\"");
  // The same while the note is down, darker after it.
  CHECK(equal(held.begin(), held.begin() + 23000, released.begin()));
  CHECK(brightness(released, 1.0, 1.5) < 0.5 * brightness(held, 1.0, 1.5));
}
