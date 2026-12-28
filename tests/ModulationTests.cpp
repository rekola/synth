#include "TestFramework.h"
#include "Sf2LayersFixture.h"

#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/audio/OfflineRenderer.h"
#include "../src/instruments/InstrumentProvider.h"
#include "../src/model/Clip.h"
#include "../src/model/ArrangementOps.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/RoutingTargets.h"
#include "../src/model/Song.h"
#include "../src/model/SongSource.h"
#include "../src/state/ModulationCurve.h"
#include "../src/state/SongState.h"
#include "../src/ui/RoutingText.h"
#include "../src/dsp/Biquad.h"
#include "../src/util/RtHeap.h"
#include "Sf2Fixture.h"

#include <cmath>
#include <thread>
#include <fstream>
#include <string>
#include <vector>

using namespace std;
using Shape = dsp::LfoSettings::Shape;

namespace {

constexpr int kRate = 44100;
// At 120 BPM a row is an eighth of a second.
constexpr double kRowsPerSecond = 8.0;

dsp::LfoSettings lfo(Shape shape, float rows = 16.0f, float phase = 0.0f) { return {shape, rows, phase}; }

string scratch(const string & name) { return string(TESTS_SCRATCH_DIR) + "/" + name; }

Song loadFrom(const string & path) {
  InstrumentProvider provider;
  Song song;
  CHECK(song.open(path, provider));
  return song;
}

// A source of the list, and a routing of a track or an instrument.
string source(const string & settings = "shape=\"square\" rows=\"16\"", const string & id = "lfo1") {
  return "<lfo id=\"" + id + "\" " + settings + "/>";
}
string routing(const string & target, const string & rest = "depth=\"-4\"", const string & id = "lfo1") {
  return "<routing source=\"" + id + "\" target=\"" + target + "\" " + rest + "/>";
}

string pressed(const string & target, const string & depth) { return routing(target, "depth=\"" + depth + "\"", "aftertouch"); }

// One note held through 32 rows. `tracks` is what <tracks> holds, with the
// track of id 0 somewhere in it.
Song makeSong(const string & instrument, const string & tracks, const string & sources = source()) {
  static int counter = 0;
  const string path = scratch("modulation" + to_string(counter++) + ".xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                 << "<song temperament=\"12edo\" tempo=\"120\">\n"
                 << "  <sources>" << sources << "</sources>\n"
                 << "  <instruments>" << instrument << "</instruments>\n"
                 << "  <tracks>" << tracks << "</tracks>\n"
                 << "  <arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-3\"/>"
                 << "<note row=\"31\" value=\"OFF\"/></pattern></arrangement>\n"
                 << "</song>\n";
  return loadFrom(path);
}

const string kSaw = "<oscillator id=\"i1\" type=\"saw\"/>";
const string kFilteredSaw = "<resonantFilter id=\"i1\" cut=\"4000\" res=\"1\"><oscillator type=\"saw\"/></resonantFilter>";

string track(const string & routings) { return "<track id=\"0\" instrument=\"i1\">" + routings + "</track>"; }

// kFilteredSaw, routed in the instrument itself.
string filteredSawWith(const string & routings) {
  return "<resonantFilter id=\"i1\" cut=\"4000\" res=\"1\"><oscillator type=\"saw\"/>" + routings + "</resonantFilter>";
}

vector<float> render(const Song & song, int block = 1024) {
  const auto result = renderSongOffline(song, ChannelConfiguration(kRate, 1), MixerType::AMBISONIC_STEREO, block);
  vector<float> left;
  for (size_t i = 0; i < result.numberOfFrames(); i++) left.push_back(result.interleaved[i * static_cast<size_t>(result.channels)]);
  return left;
}

// How much of the signal is in its high frequencies, between two times.
double brightness(const vector<float> & x, double from, double to) {
  double difference = 0.0, energy = 1e-20;
  for (auto i = static_cast<size_t>(from * kRate) + 1; i < static_cast<size_t>(to * kRate) && i < x.size(); i++) {
    CHECK(isfinite(x[i]));
    difference += static_cast<double>(x[i] - x[i - 1]) * static_cast<double>(x[i] - x[i - 1]);
    energy += static_cast<double>(x[i]) * static_cast<double>(x[i]);
  }
  return difference / energy;
}

// A square wave on one side holds the depth for the first second of a cycle of
// 16 rows and the base for the second.
void checkDarkThenBright(const Song & song) {
  const auto x = render(song);
  CHECK(brightness(x, 0.2, 0.8) < 0.5 * brightness(x, 1.2, 1.8));
  CHECK(brightness(x, 2.2, 2.8) < 0.5 * brightness(x, 3.2, 3.8));
}

const string kSquare = routing("resonantFilter.cutoff");

int firstTrack(const Song & song) { return song.getMasterTrack().getChildren()[0]->getInternalId(); }
int firstInstrument(const Song & song) { return song.getInstrumentPool().getByIndex(0)->getInternalId(); }

} // namespace

TEST(lfo_shapes_and_phase) {
  auto at = [](const dsp::LfoSettings & s, double rows) { return dsp::lfoValue(s, rows, kRowsPerSecond); };
  CHECK_NEAR(at(lfo(Shape::SINE), 4), 1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE), 12), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::TRIANGLE), 2), 0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::TRIANGLE), 12), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SAW_UP), 4), -0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SAW_DOWN), 4), 0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SQUARE), 4), 1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SQUARE), 12), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, 16, 90), 0), 1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, 16, 90), 16), 1.0f, 1e-5f);
  // A jump takes a while, and no cycle is faster than the limit.
  for (auto shape : {Shape::SQUARE, Shape::SAW_UP, Shape::SAW_DOWN}) {
    double previous = at(lfo(shape), 15.9);
    for (double rows = 15.9; rows < 16.2; rows += 0.001 * kRowsPerSecond) {
      const double value = at(lfo(shape), rows);
      CHECK(fabs(value - previous) < 0.5);
      previous = value;
    }
  }
  CHECK_NEAR(dsp::lfoCyclesPerRow(lfo(Shape::SINE, 0.001f), kRowsPerSecond) * kRowsPerSecond, dsp::kMaxLfoHertz, 1e-9);
}

TEST(routings_to_one_parameter_add_each_with_its_depth_and_sides) {
  const ChannelConfiguration config(48000, 1);
  auto first = [&](const CurveSpec & spec) {
    RenderContext context(config);
    context.setBpm(120);
    context.addRowStart(0, 0, 4, 4, config.getSampleInterval(120));
    ModulationCurve curve(kRate);
    ModulationScratch scratch;
    curve.set(&spec);
    return curve.render(64, context, 1, scratch)[0];
  };
  // A quarter into the cycle: the sine is at its top.
  const auto sine = lfo(Shape::SINE);
  CurveSpec spec;
  spec.add({sine, 2, true});
  CHECK_NEAR(first(spec), 2.0f, 1e-4f);
  spec.add({sine, -1, false});
  CHECK_NEAR(first(spec), 1.0f, 1e-4f);
}

TEST(fresh_and_replaced_modulation_routings_need_no_realtime_allocations) {
  rt_heap::initialize();
  CurveSpec original;
  for (int i = 0; i < 16; ++i) original.add({lfo(Shape::SINE), 1.0f, true});
  auto extended = original;
  extended.add({lfo(Shape::SINE), 2.0f, true});
  CHECK(original.terms().size() == 16);
  CHECK(extended.terms().size() == 17);
  const ChannelConfiguration config(48000, 1);
  RenderContext context(config);
  context.setBpm(120);
  context.addRowStart(0, 0, 4, 4, config.getSampleInterval(120));
  ModulationCurve curve(kRate);
  ModulationScratch buffer;
  rt_heap::Stats stats;
  float first = 0.0f, changed = 0.0f;
  thread([&] {
    rt_heap::enter();
    rt_heap::resetStats();
    curve.set(&extended);
    first = curve.render(64, context, 1, buffer)[0];
    curve.set(&original);
    changed = curve.render(64, context, 1, buffer)[0];
    curve.set(nullptr);
    curve.render(64, context, 1, buffer);
    stats = rt_heap::stats();
    rt_heap::leave();
  }).join();
  CHECK_NEAR(first, 18.0f, 1e-4f);
  CHECK_NEAR(changed, 18.0f, 1e-2f); // a replacement ramps from the preceding block
  CHECK(stats.pool_allocations == 0);
  CHECK(stats.misses == 0);
}

TEST(all_shared_and_local_routes_are_compiled) {
  string sources, shared;
  for (int i = 1; i <= 16; ++i) {
    const string name = "lfo" + to_string(i);
    sources += source("shape=\"sine\"", name);
    shared += routing("resonantFilter.cutoff", "depth=\"1\"", name);
  }
  sources += source("shape=\"sine\"", "lfo17");
  auto song = makeSong(filteredSawWith(shared), track(routing("resonantFilter.cutoff", "depth=\"2\"", "lfo17")), sources);
  const auto content = song.readContent();
  const auto & spec = content->tracks->curves.at(firstTrack(song)).voice[static_cast<size_t>(voiceCurveOf(ModulationTarget::RESONANT_FILTER_CUTOFF))];
  CHECK(spec.terms().size() == 17);
}

TEST(an_lfo_curve_follows_the_rows_not_the_blocks) {
  // A rate at which a row is a whole number of samples.
  const ChannelConfiguration config(48000, 1);
  const int row_samples = config.getSampleInterval(120);
  CurveSpec spec;
  spec.add({lfo(Shape::SINE, 8), 2, true});
  // The curve from row `first` on, over `rows` rows, rendered in blocks of `block`.
  auto run = [&](int first, int rows, int block) {
    RenderContext context(config);
    context.setBpm(120);
    for (int r = 0; r < rows; r++) context.addRowStart(r * row_samples, r * row_samples, first + r, first + r, row_samples);
    ModulationCurve curve(kRate);
    ModulationScratch scratch;
    curve.set(&spec);
    vector<float> out;
    for (int done = 0; done < rows * row_samples; done += block) {
      const int frames = min(block, rows * row_samples - done);
      const float * values = curve.render(frames, context, 1, scratch);
      CHECK(values != nullptr);
      out.insert(out.end(), values, values + frames);
      context.updateFrameOffset(-frames);
    }
    return out;
  };
  const auto whole = run(0, 24, 1024), pieces = run(0, 24, 333), later = run(16, 8, 1024);
  CHECK(whole.size() == pieces.size());
  for (size_t i = 0; i < whole.size(); i += 17) CHECK_NEAR(whole[i], pieces[i], 1e-5f);
  for (size_t i = 0; i < later.size(); i += 17) CHECK_NEAR(later[i], whole[i + static_cast<size_t>(16 * row_samples)], 1e-5f);
}

TEST(sources_and_routings_are_saved_loaded_and_undone) {
  auto song = makeSong(kFilteredSaw, track(""), "");
  const int id = firstTrack(song), instrument = firstInstrument(song);
  CHECK(song.getSources().empty());

  const auto name = song.addSource("lfo");
  CHECK(name == "lfo1");
  CHECK(song.editSource(name, [](SongSource & edited) { edited.settings = lfo(Shape::TRIANGLE, 1.5f, 90); }));
  const Routing on_track{name, kResonantFilterCutoff.name, false, -1.5f, true};
  const Routing in_instrument{name, kResonantFilterCutoff.name, false, -0.5f, false};
  CHECK(song.setRoutings(id, {on_track}));
  CHECK(song.setRoutings(instrument, {in_instrument}));
  CHECK(song.countRoutings(name) == 2);
  const auto sources = song.getSources();

  const string path = scratch("modulation_saved.xml");
  CHECK(song.save(path));
  auto loaded = loadFrom(path);
  CHECK(loaded.getSources() == sources);
  CHECK(loaded.getRoutings(firstTrack(loaded)) == vector<Routing>{on_track});
  CHECK(loaded.getRoutings(firstInstrument(loaded)) == vector<Routing>{in_instrument});

  CHECK(song.undo());
  CHECK(song.getRoutings(instrument).empty());
  CHECK(song.redo());
  CHECK(song.getRoutings(instrument) == vector<Routing>{in_instrument});
}

TEST(removing_a_source_takes_its_routings_in_one_step) {
  auto song = makeSong(filteredSawWith(kSquare), track(kSquare + routing("resonantFilter.cutoff", "depth=\"-1\"", "lfo2")),
                       source() + source("rows=\"4\"", "lfo2"));
  const int id = firstTrack(song), instrument = firstInstrument(song);
  CHECK(song.removeSource("lfo1") == 2);
  CHECK(song.getSources().size() == 1);
  CHECK(song.getRoutings(instrument).empty());
  CHECK(song.getRoutings(id).size() == 1 && song.getRoutings(id)[0].source == "lfo2");
  CHECK(song.undo());
  CHECK(song.getSources().size() == 2);
  CHECK(song.countRoutings("lfo1") == 2);
  CHECK(song.removeSource("lfo7") == -1);
}

TEST(a_new_source_takes_the_lowest_number_nothing_uses) {
  auto song = makeSong(kFilteredSaw, track(routing("resonantFilter.cutoff", "depth=\"-1\"", "lfo2")), "");
  CHECK(song.addSource("lfo") == "lfo1");
  // A routing from the file still names lfo2.
  CHECK(song.addSource("lfo") == "lfo3");
}

TEST(what_a_routing_can_move_is_what_the_track_has) {
  auto names = [](const Song & song) {
    vector<string> out;
    int leaf = firstTrack(song);
    if (song.getMasterTrack().getChildren()[0]->getChildren().size()) leaf = song.getMasterTrack().getChildren()[0]->getChildren()[0]->getInternalId();
    for (auto & target : routingTargets(song.getMasterTrack(), leaf, song.getInstrumentPool()))
      out.push_back(string(target.parameter->name) + (target.around_track ? " around" : ""));
    return out;
  };
  CHECK((names(makeSong(kSaw, track(""))) == vector<string>{"note.pitch", "track.volume"}));
  CHECK((names(makeSong(kFilteredSaw, track(""))) == vector<string>{"resonantFilter.cutoff", "note.pitch", "track.volume"}));
  CHECK((names(makeSong("<envelope id=\"i1\"><fm index=\"2\"/></envelope>", track(""))) == vector<string>{"fm.index", "note.pitch", "track.volume"}));
  CHECK((names(makeSong(kSaw, "<resonantFilter cut=\"500\">" + track("") + "</resonantFilter>")) == vector<string>{"note.pitch", "resonantFilter.cutoff around", "track.volume"}));
  // Noise has no pitch to move.
  CHECK((names(makeSong("<noise id=\"i1\"/>", track(""))) == vector<string>{"track.volume"}));
}

TEST(a_routing_in_an_instrument_applies_on_every_track_that_uses_it_and_adds_to_the_tracks_own) {
  const string two = track("") + "<track id=\"1\" instrument=\"i1\"/>";
  auto notes = [](Song & song) {
    song.getArrangement().setNote(0, song.getMasterTrack().getChildren()[1]->getInternalId(), 0, Note(60, 161));
  };
  auto both = makeSong(filteredSawWith(kSquare), two);
  auto each = makeSong(kFilteredSaw, track(kSquare) + "<track id=\"1\" instrument=\"i1\">" + kSquare + "</track>");
  notes(both);
  notes(each);
  CHECK(render(both) == render(each));

  const string half = routing("resonantFilter.cutoff", "depth=\"-2\"");
  CHECK(render(makeSong(filteredSawWith(half), track(half))) == render(makeSong(kFilteredSaw, track(kSquare))));
}

TEST(an_lfo_moves_the_filter_in_each_voice) { checkDarkThenBright(makeSong(kFilteredSaw, track(kSquare))); }

TEST(an_lfo_moves_the_filter_around_its_track) {
  const string around = routing("resonantFilter.cutoff", "on=\"track\" depth=\"-4\"");
  checkDarkThenBright(makeSong(kSaw, "<resonantFilter cut=\"4000\" res=\"1\">" + track(around) + "</resonantFilter>"));
}

TEST(an_lfo_moves_the_modulation_index_the_same_at_any_block_size) {
  const auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", track(routing("fm.index")));
  checkDarkThenBright(song);
  const auto a = render(song, 1024), b = render(song, 171);
  float worst = 0.0f;
  for (size_t i = 0; i < min(a.size(), b.size()); i++) worst = max(worst, fabsf(a[i] - b[i]));
  CHECK(worst < 1e-3f);
}

TEST(an_lfo_moves_the_soundfont_cutoff) {
  const string font = scratch("modulation_layers.sf2");
  sf2fixture::writeLayersSf2(font);
  InstrumentProvider provider;
  provider.loadSoundFont(font);
  const string path = scratch("modulation_sf2.xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"120\">"
                 << "<sources>" << source() << "</sources><instruments><instrument id=\"i1\" from=\"native:SynthTest Layers\"/></instruments>"
                 << "<tracks>" << track(routing("soundfont.cutoff", "depth=\"-7\"")) << "</tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-4\"/><note row=\"31\" value=\"OFF\"/></pattern></arrangement></song>\n";
  Song song;
  CHECK(song.open(path, provider));
  const auto x = render(song);
  CHECK(brightness(x, 0.2, 0.8) < 0.7 * brightness(x, 1.2, 1.8));
}

TEST(a_routing_with_no_depth_parameter_or_source_leaves_the_sound_as_it_was) {
  const auto plain = render(makeSong(kFilteredSaw, track("")));
  for (auto unheard : {routing("resonantFilter.cutoff", ""), routing("fm.index"), routing("nothing"), routing("resonantFilter.cutoff", "depth=\"-4\"", "lfo9"),
                       routing("resonantFilter.cutoff", "depth=\"-4\"", "velocity")}) {
    const auto with = render(makeSong(kFilteredSaw, track(unheard)));
    CHECK(with == plain);
  }
}

namespace {

// The W channel of `blocks` blocks of the song as it is played, with `change` made half way.
vector<float> play(Song & song, int buffered_ahead, int workers, const function<void(Song &)> & change = {}) {
  const ChannelConfiguration config(kRate, 1);
  SongState state(config);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  state.initialize(song);
  if (buffered_ahead) {
    state.setBuffered(true);
    state.setRenderAhead(buffered_ahead);
  }
  if (workers) {
    state.setRenderWorkers(workers);
    state.setWorkersLockstep(true);
  }
  state.setIsPlaying(true);
  vector<float> out;
  constexpr int kBlock = 128, kBlocks = 1200;
  for (int i = 0; i < kBlocks; i++) {
    if (change && i == kBlocks / 4) change(song);
    state.renderBlock(kBlock, song, *mixer);
    auto data = mixer->encode();
    out.insert(out.end(), data.getChannelData(0), data.getChannelData(0) + kBlock);
  }
  state.quiesceWorkers();
  return out;
}

} // namespace

TEST(an_lfo_is_the_same_rendered_ahead_and_on_workers) {
  const auto routed = track(routing("fm.index", "depth=\"-4\" sides=\"two\""));
  auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", routed, source("rows=\"6\""));
  const auto direct = play(song, 0, 0);
  for (int workers : {0, 2}) {
    const auto other = play(song, 1024, workers);
    // Rendering ahead only delays it, by the lead.
    float worst = 0.0f;
    for (size_t i = 0; i + 1024 < direct.size(); i++) worst = max(worst, fabsf(direct[i] - other[i + 1024]));
    CHECK(worst < 1e-3f);
  }
}

TEST(an_lfo_set_while_a_note_is_held_is_heard_at_once) {
  const auto set = [](Song & song) {
    CHECK(song.setRoutings(firstTrack(song), {{"lfo1", kResonantFilterCutoff.name, false, -5, false}}));
  };
  for (int ahead : {0, 1024}) {
    const auto sine = source("shape=\"sine\" rows=\"4\" phase=\"90\"");
    auto plain = makeSong(kFilteredSaw, track(""), sine), changed = makeSong(kFilteredSaw, track(""), sine);
    const auto a = play(plain, ahead, 0), b = play(changed, ahead, 0, set);
    // The same until the edit, then darker; the note goes on.
    CHECK(brightness(b, 0.1, 0.6) > 0.9 * brightness(a, 0.1, 0.6));
    CHECK(brightness(b, 1.0, 3.0) < 0.7 * brightness(a, 1.0, 3.0));
    float loudest = 0.0f;
    for (size_t i = static_cast<size_t>(1.0 * kRate); i < static_cast<size_t>(1.1 * kRate); i++) loudest = max(loudest, fabsf(b[i]));
    CHECK(loudest > 0.001f);
  }
}

TEST(a_launched_clip_counts_its_lfo_from_the_launch) {
  for (int ahead : {0, 1024}) {
    auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", track(routing("fm.index")));
    const int id = song.getMasterTrack().getChildren()[0]->getInternalId();
    Clip clip(id);
    clip.setLength(32);
    clip.getLeafPattern().setNote(0, 0, Note(48, 100));
    song.addClip(std::move(clip));

    const ChannelConfiguration config(kRate, 1);
    SongState state(config);
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    song.setTimeSignature(TimeSignature{2, 4});
    state.initialize(song);
    if (ahead) {
      state.setBuffered(true);
      state.setRenderAhead(ahead);
    }
    state.setIsPlaying(true);
    vector<float> out;
    auto play = [&](int rows) {
      for (int i = 0; i < rows * 16; i++) {
        state.renderBlock(config.getSampleInterval(120) / 16, song, *mixer);
        auto data = mixer->encode();
        out.insert(out.end(), data.getChannelData(0), data.getChannelData(0) + data.numberOfFrames());
      }
    };
    // Launched on the bar at row 8, half a cycle in: counted from the song the
    // LFO would be at its base there.
    play(7);
    state.queueLaunch(id, 0, 1);
    play(32);
    const double launch = 8.0 / kRowsPerSecond;
    CHECK(brightness(out, launch + 0.2, launch + 0.8) < 0.5 * brightness(out, launch + 1.2, launch + 1.8));
  }
}

namespace {

enum class Jump { NONE,
                  SEEK,
                  PATTERN_BREAK,
                  CLIP_LOOP,
                  SELECTION,
                  SELECTION_AND_SEEK };

constexpr int kRows = 48;
// Blocks to a row, each shorter than the render-ahead lead.
constexpr int kParts = 50;

// A note on every row, so what a row sounds like depends on the LFO there and
// on nothing before it.
struct Rows {
  Song song = makeSong("<fm id=\"i1\" index=\"4\"/>", track(routing("fm.index", "depth=\"-3\"")), source("rows=\"12\""));
  int id = song.getMasterTrack().getChildren()[0]->getInternalId();

  explicit Rows(Jump jump, const char * command = nullptr) {
    auto arrangement = song.getArrangement();
    if (command)
      for (int row = 2; row < 40; row++) arrangement.setCommand(row, id, Command(command));
    for (int row = 0; row < kRows; row++) arrangement.setNote(row, id, 0, Note(48, 161));
    if (jump == Jump::PATTERN_BREAK) arrangement.setCommand(5, id, Command("ZB00"));
    if (jump == Jump::CLIP_LOOP) {
      // Rows 8 on come from a clip of four rows going round, which is no
      // multiple of the LFO's cycle.
      Clip clip(id);
      clip.setLength(4);
      clip.setLooping(true);
      for (int row = 0; row < 4; row++) clip.getLeafPattern().setNote(row, 0, Note(48, 161));
      song.addClip(std::move(clip));
      placeClipInstance(song, id, 8, 0);
    }
  }
};

// What was heard of each row the sequencer went through: the song row and the
// samples of the W channel.
struct Heard {
  int row;
  vector<float> samples;
};

vector<Heard> listen(Jump jump, int ahead, int workers, int steps, const char * command = nullptr) {
  Rows rows(jump, command);
  // A rate at which a row is a whole number of samples.
  const ChannelConfiguration config(48000, 1);
  const int row_samples = config.getSampleInterval(120);
  SongState state(config);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  state.initialize(rows.song);
  if (ahead) {
    state.setBuffered(true);
    state.setRenderAhead(ahead);
  }
  if (workers) {
    state.setRenderWorkers(workers);
    state.setWorkersLockstep(true);
  }
  state.setIsPlaying(true);
  vector<float> out;
  vector<int> order;
  auto block = [&] {
    state.renderBlock(row_samples / kParts, rows.song, *mixer);
    auto data = mixer->encode();
    out.insert(out.end(), data.getChannelData(0), data.getChannelData(0) + data.numberOfFrames());
  };
  for (int step = 0; step < steps; step++) {
    if (step == 7 && jump == Jump::SEEK) state.setPosition(29);
    if (step == 15 && jump == Jump::SEEK) state.setPosition(3); // and back
    if (step == 6 && (jump == Jump::SELECTION || jump == Jump::SELECTION_AND_SEEK)) state.setRealtimeTrack(rows.id);
    if (step == 12 && jump == Jump::SELECTION_AND_SEEK) state.setPosition(33);
    if (step == 18 && (jump == Jump::SELECTION || jump == Jump::SELECTION_AND_SEEK)) state.setRealtimeTrack(nullopt);
    order.push_back(state.getAbsolutePosition());
    for (int part = 0; part < kParts; part++) block();
  }
  for (int i = 0; i < kParts; i++) block(); // the lead
  state.quiesceWorkers();
  vector<Heard> heard;
  for (size_t i = 0; i < order.size(); i++) {
    const size_t from = i * static_cast<size_t>(row_samples) + static_cast<size_t>(ahead);
    heard.push_back({order[i], vector<float>(out.begin() + static_cast<ptrdiff_t>(from), out.begin() + static_cast<ptrdiff_t>(from + static_cast<size_t>(row_samples)))});
  }
  return heard;
}

// The largest difference between two rows, past the change of notes.
float apart(const vector<float> & a, const vector<float> & b) {
  float worst = 0.0f;
  for (size_t i = kRate / 40; i < min(a.size(), b.size()); i++) worst = max(worst, fabsf(a[i] - b[i]));
  return worst;
}

} // namespace

// The cycle of a run of command rows is read back from the pattern.
TEST(a_vibrato_command_after_a_seek_is_where_playing_from_the_start_would_have_it) {
  const auto from_start = listen(Jump::NONE, 0, 0, kRows, "0V3F");
  const auto heard = listen(Jump::SEEK, 0, 0, 24, "0V3F");
  // The comparison would see a cycle that was off by a row.
  CHECK(apart(from_start[10].samples, from_start[11].samples) > 0.01f);
  for (const auto & row : heard) CHECK(apart(row.samples, from_start[static_cast<size_t>(row.row)].samples) <= 2e-3f);
}

TEST(an_lfo_after_a_jump_is_where_playing_from_the_start_would_have_it) {
  const auto from_start = listen(Jump::NONE, 0, 0, kRows);
  for (int i = 0; i < kRows; i++) CHECK(from_start[static_cast<size_t>(i)].row == i);
  // The comparison would see a phase that was off by a row.
  for (int i = 1; i + 1 < 12; i++) CHECK(apart(from_start[static_cast<size_t>(i)].samples, from_start[static_cast<size_t>(i + 1)].samples) > 0.01f);

  for (auto jump : {Jump::SEEK, Jump::PATTERN_BREAK, Jump::CLIP_LOOP, Jump::SELECTION, Jump::SELECTION_AND_SEEK}) {
    for (auto [ahead, workers] : {pair{0, 0}, pair{1024, 0}, pair{1024, 2}}) {
      const auto heard = listen(jump, ahead, workers, 24);
      int compared = 0, wrong = 0;
      for (size_t i = 0; i < heard.size(); i++) {
        // A row next to where the position was moved, or the track changed
        // renderer, is heard through a crossfade.
        const bool moved = (i > 0 && heard[i].row != heard[i - 1].row + 1) || (i + 1 < heard.size() && heard[i + 1].row != heard[i].row + 1);
        const bool switched = (jump == Jump::SELECTION || jump == Jump::SELECTION_AND_SEEK) && ((i >= 5 && i <= 8) || (i >= 17 && i <= 20));
        if (ahead && (moved || switched)) continue;
        compared++;
        if (apart(heard[i].samples, from_start[static_cast<size_t>(heard[i].row)].samples) > 2e-3f) {
          wrong++;
        }
      }
      CHECK(compared >= 14);
      CHECK(wrong == 0);
    }
  }
}

// Evaluating the LFOs takes nothing from the heap: a song with them asks for
// no more than the same song without.
TEST(an_active_lfo_allocates_nothing_on_the_audio_thread) {
  rt_heap::initialize();
  auto counted = [](int variant) {
    const bool with_lfo = variant > 0;
    const string fm = with_lfo ? routing("fm.index", "depth=\"-3\"") : "";
    const string around = with_lfo ? routing("resonantFilter.cutoff", "on=\"track\" depth=\"-3\"") : "";
    const string voice = with_lfo ? routing("resonantFilter.cutoff", "depth=\"-3\"") +
                                        (variant == 2 ? routing("note.pitch", "depth=\"40\" sides=\"two\"") + routing("track.volume", "depth=\"-6\"") : "") +
                                        (variant == 3 ? pressed("resonantFilter.cutoff", "2") + pressed("note.pitch", "100") + pressed("track.volume", "6") : "") +
                                        (variant == 4 ? routing("resonantFilter.cutoff", "depth=\"-2\"", "lfo2") + routing("note.pitch", "depth=\"40\"", "lfo2") +
                                                            routing("track.volume", "depth=\"-6\"", "lfo2")
                                                      : "") : "";
    auto song = makeSong(kFilteredSaw + "<fm id=\"i2\" index=\"4\"/><oscillator id=\"i3\" type=\"saw\"/>",
                         "<track id=\"0\" instrument=\"i1\">" + voice + "</track><track id=\"1\" instrument=\"i2\">" + fm + "</track>" +
                             "<resonantFilter cut=\"3000\"><track id=\"2\" instrument=\"i3\">" + around + "</track></resonantFilter>",
                         source("rows=\"3\"") + source("rate=\"hertz\" hertz=\"5\" restart=\"note\"", "lfo2"));
    auto arrangement = song.getArrangement();
    vector<int> ids = {song.getMasterTrack().getChildren()[0]->getInternalId(), song.getMasterTrack().getChildren()[1]->getInternalId(),
                       song.getMasterTrack().getChildren()[2]->getChildren()[0]->getInternalId()};
    for (int id : ids)
      for (int row = 0; row < 64; row += 2) arrangement.setNote(row, id, 0, Note(48 + row % 5, 100));
    const ChannelConfiguration config(48000, 1);
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setIsPlaying(true);
    rt_heap::Stats stats;
    thread([&] {
      rt_heap::enter();
      for (int block = 0; block < 600; block++) state.renderBlock(128, song, *mixer);
      rt_heap::resetStats();
      for (int block = 0; block < 1500; block++) {
        state.renderBlock(128, song, *mixer);
        mixer->encode();
      }
      stats = rt_heap::stats();
      rt_heap::leave();
    }).join();
    return stats;
  };
  const auto without = counted(0), with = counted(1);
  CHECK(with.misses == 0);
  CHECK(with.foreign_frees == 0);
  CHECK(with.pool_allocations == without.pool_allocations);
  // A routed pitch renders in shorter chunks, each with a buffer of its own.
  const auto bent = counted(2);
  CHECK(bent.misses == 0);
  CHECK(bent.foreign_frees == 0);
  const auto pressed_by_hand = counted(3);
  CHECK(pressed_by_hand.misses == 0);
  CHECK(pressed_by_hand.foreign_frees == 0);
  const auto from_the_note = counted(4);
  CHECK(from_the_note.misses == 0);
  CHECK(from_the_note.foreign_frees == 0);
}

// The widest square on the SoundFont filter: a 110 Hz sine, two octaves either
// side of the base, what is above 3 kHz against the sine itself.
TEST(a_modulated_soundfont_filter_steps_quietly) {
  const string path = scratch("modulation_sine.sf2");
  constexpr int kPeriod = 400; // 110.25 Hz
  vector<int16_t> pcm;
  for (int i = 0; i < kPeriod * 200; i++) pcm.push_back(static_cast<int16_t>(lround(16000.0 * sin(2.0 * M_PI * (i % kPeriod) / kPeriod))));
  pcm.insert(pcm.end(), 46, 0);
  const uint32_t length = kPeriod * 200;
  double worst = -200.0;
  for (float base : {1100.0f, 2200.0f, 5000.0f}) {
    for (int centibels : {0, 120}) { // a Q of 1 and of 4
      const auto cents = static_cast<int16_t>(lround(1200.0 * log2(static_cast<double>(base) / 8.176)));
      sf2fixture::PresetSpec preset{"Sine", 0, {sf2fixture::GenSpec{8, cents}, sf2fixture::GenSpec{9, static_cast<int16_t>(centibels)}, sf2fixture::GenSpec{54, 1}}, {}};
      sf2fixture::writeMinimalSf2(path, {preset}, pcm, {{0, length, kPeriod, length - kPeriod}});
      InstrumentProvider provider;
      provider.loadSoundFont(path);
      auto instrument = provider.tryGetByLiteralName("native:Sine");
      CHECK(instrument != nullptr);
      const ChannelConfiguration config(kRate, 1);
      auto voice = instrument->playNote(config, {}, SpatialMode{}, Tuning::EDO12, 1.0f, 0.8f, 60, SendLevels{}, NoteCoordinate{});
      CHECK(voice != nullptr);
      RenderContext context(config);
      context.setBpm(120);
      ModulationCurve curve(kRate);
      ModulationScratch scratch;
      CurveSpec spec;
      spec.add({lfo(Shape::SQUARE, 2), 2, true});
      curve.set(&spec);
      vector<float> x;
      for (int i = 0; i < 100; i++) {
        voice->setModulation(ModulationTarget::SOUNDFONT_CUTOFF, curve.render(1024, context, 0, scratch));
        auto data = voice->render(1024);
        const float * w = data.getChannelData(0);
        x.insert(x.end(), w, w + 1024);
      }
      Biquad<double> first(FilterType::highpass), second(FilterType::highpass);
      first.set(3000.0 / kRate, 0.541);
      second.set(3000.0 / kRate, 1.307);
      double above = 1e-12, peak = 1e-12;
      for (size_t i = 0; i < x.size(); i++) {
        const double v = second.process(first.process(x[i]));
        if (i < kRate / 2) continue;
        above = max(above, fabs(v));
        peak = max(peak, static_cast<double>(fabsf(x[i])));
      }
      const double db = 20.0 * log10(above / peak);
      worst = max(worst, db);
    }
  }
  CHECK(worst < -34.0);
}

#ifdef SYNTH_TESTS_HAVE_UI // routingtext is in synth_ui
TEST(a_routing_says_what_keeps_it_from_being_heard) {
  auto told = [](const string & instrument, const string & routed) {
    auto song = makeSong(instrument, track(routed));
    return routingtext::obstacle(song, firstTrack(song), song.getRoutings(firstTrack(song))[0]);
  };
  auto says = [](const string & text, const char * part) { return text.find(part) != string::npos; };
  const string filter = routing("resonantFilter.cutoff", "depth=\"-2\"");

  CHECK(told(kFilteredSaw, filter).empty());
  CHECK(says(told(kSaw, filter), "Not on this track"));
  CHECK(says(told(kFilteredSaw, routing("resonantFilter.cutoff", "depth=\"-2\"", "lfo9")), "No such source"));
  CHECK(says(told("<resonantFilter id=\"i1\"><oscillator type=\"saw\"/></resonantFilter>", filter), "cannot be opened"));
  CHECK(says(told("<resonantFilter id=\"i1\" cutmin=\"0\" cutmax=\"3000\"><oscillator type=\"saw\"/></resonantFilter>", filter), "at rest"));
  CHECK(says(told("<fm id=\"i1\" index=\"0\"/>", routing("fm.index")), "index is 0"));
  CHECK(says(told("<resonantFilter id=\"i1\" cut=\"2000\" res=\"4\"><oscillator type=\"saw\"/></resonantFilter>", filter), "held at 3.5"));
}
#endif

namespace {

// Cycles a second between two times, from the rising zero crossings.
double frequency(const vector<float> & x, double from, double to) {
  double first = -1.0, last = -1.0;
  int cycles = 0;
  for (auto i = static_cast<size_t>(from * kRate) + 1; i < static_cast<size_t>(to * kRate) && i < x.size(); i++) {
    if (x[i - 1] >= 0.0f || x[i] < 0.0f) continue;
    const double at = static_cast<double>(i - 1) + static_cast<double>(x[i - 1]) / static_cast<double>(x[i - 1] - x[i]);
    if (first < 0.0) first = at;
    else cycles++;
    last = at;
  }
  return cycles ? cycles * kRate / (last - first) : 0.0;
}

double level(const vector<float> & x, double from, double to) {
  double energy = 1e-20;
  for (auto i = static_cast<size_t>(from * kRate); i < static_cast<size_t>(to * kRate) && i < x.size(); i++) energy += static_cast<double>(x[i]) * static_cast<double>(x[i]);
  return 10.0 * log10(energy);
}

const string kSine = "<oscillator id=\"i1\" type=\"sine\"/>";

} // namespace

TEST(a_routing_to_the_pitch_is_counted_in_cents) {
  // A square on one side: an octave up for the first half of the cycle.
  const auto plain = render(makeSong(kSine, track("")));
  for (auto instrument : {kSine, string("<fm id=\"i1\" index=\"0\"/>")}) {
    const auto x = render(makeSong(instrument, track(routing("note.pitch", "depth=\"1200\""))));
    CHECK_NEAR(frequency(x, 0.2, 0.8) / frequency(plain, 0.2, 0.8), 2.0, 0.01);
    CHECK_NEAR(frequency(x, 1.2, 1.8) / frequency(plain, 1.2, 1.8), 1.0, 0.01);
  }
}

TEST(a_routing_to_the_pitch_moves_a_soundfont_note) {
  const string font = scratch("modulation_pitch.sf2");
  constexpr int kPeriod = 100;
  vector<int16_t> pcm;
  for (int i = 0; i < kPeriod * 400; i++) pcm.push_back(static_cast<int16_t>(lround(16000.0 * sin(2.0 * M_PI * (i % kPeriod) / kPeriod))));
  pcm.insert(pcm.end(), 46, 0);
  constexpr uint32_t kLength = kPeriod * 400;
  sf2fixture::writeMinimalSf2(font, {sf2fixture::PresetSpec{"Sine", 0, {sf2fixture::GenSpec{54, 1}}, {}}}, pcm, {{0, kLength, kPeriod, kLength - kPeriod}});
  InstrumentProvider provider;
  provider.loadSoundFont(font);
  auto renderWith = [&](const string & routings) {
    const string path = scratch("modulation_pitch.xml");
    ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"120\">"
                   << "<sources>" << source() << "</sources><instruments><instrument id=\"i1\" from=\"native:Sine\"/></instruments>"
                   << "<tracks>" << track(routings) << "</tracks>"
                   << "<arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-4\"/><note row=\"31\" value=\"OFF\"/></pattern></arrangement></song>\n";
    Song song;
    CHECK(song.open(path, provider));
    return render(song);
  };
  const auto plain = renderWith(""), x = renderWith(routing("note.pitch", "depth=\"1200\""));
  CHECK_NEAR(frequency(x, 0.2, 0.8) / frequency(plain, 0.2, 0.8), 2.0, 0.01);
  CHECK_NEAR(frequency(x, 1.2, 1.8) / frequency(plain, 1.2, 1.8), 1.0, 0.01);
}

TEST(a_routing_to_the_volume_is_counted_in_decibels) {
  const auto plain = render(makeSong(kSine, track("")));
  const auto x = render(makeSong(kSine, track(routing("track.volume", "depth=\"-12\""))));
  CHECK_NEAR(level(x, 0.2, 0.8) - level(plain, 0.2, 0.8), -12.0, 0.2);
  CHECK_NEAR(level(x, 1.2, 1.8) - level(plain, 1.2, 1.8), 0.0, 0.2);
}

namespace {

// A sine on one held note, with the commands in the track's own pattern.
Song songWithCommands(const string & commands) {
  static int counter = 0;
  const string path = scratch("modulation_commands" + to_string(counter++) + ".xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"120\">"
                 << "<instruments>" << kSine << "</instruments><tracks>" << track("") << "</tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-4\"/><note row=\"31\" value=\"OFF\"/>"
                 << commands << "</pattern></arrangement></song>\n";
  return loadFrom(path);
}

string onRows(int from, int to, const string & data) {
  string commands;
  for (int row = from; row < to; row++) commands += "<command row=\"" + to_string(row) + "\" data=\"" + data + "\"/>";
  return commands;
}

} // namespace

// 0V1F: a cycle in 16 rows (two seconds here), 15/16 of a semitone either way.
TEST(a_vibrato_command_moves_the_pitch_on_its_rows_only) {
  const auto plain = render(songWithCommands(""));
  const auto x = render(songWithCommands(onRows(0, 16, "0V1F")));
  const double peak = pow(2.0, 93.75 / 1200.0);
  CHECK_NEAR(frequency(x, 0.4, 0.6) / frequency(plain, 0.4, 0.6), peak, 0.01);
  CHECK_NEAR(frequency(x, 1.4, 1.6) / frequency(plain, 1.4, 1.6), 1.0 / peak, 0.01);
  CHECK_NEAR(frequency(x, 2.4, 2.6) / frequency(plain, 2.4, 2.6), 1.0, 0.002);
  // A 0 keeps what the run had.
  CHECK(render(songWithCommands(onRows(0, 1, "0V1F") + onRows(1, 16, "0V00"))) == x);
  // Nothing to keep: nothing happens.
  CHECK(render(songWithCommands(onRows(0, 16, "0V00"))) == plain);
}

// 0T1F: down 22.5 dB at the middle of a 16-row cycle, and back.
TEST(a_tremolo_command_lowers_the_volume_on_its_rows_only) {
  const auto plain = render(songWithCommands(""));
  const auto x = render(songWithCommands(onRows(0, 16, "0T1F")));
  CHECK_NEAR(level(x, 0.98, 1.02) - level(plain, 0.98, 1.02), -22.5, 0.5);
  CHECK_NEAR(level(x, 2.4, 2.6) - level(plain, 2.4, 2.6), 0.0, 0.1);
}

// A run that ends in the middle of its cycle lets go over a few milliseconds.
TEST(a_tremolo_command_ends_without_a_step) {
  const auto plain = render(songWithCommands(""));
  const auto x = render(songWithCommands(onRows(0, 8, "0T1F")));
  const auto gain = [&](double at) { return level(x, at, at + 0.002) - level(plain, at, at + 0.002); };
  CHECK(gain(0.996) < -20.0);
  CHECK(gain(1.001) < -5.0 && gain(1.001) > -22.0);
  CHECK_NEAR(gain(1.02), 0.0, 0.1);
}

TEST(vibrato_and_tremolo_commands_do_not_depend_on_the_block_size) {
  const auto song = songWithCommands(onRows(0, 7, "0VA8") + onRows(3, 12, "0T68"));
  const auto a = render(song, 1024), b = render(song, 171);
  float worst = 0.0f;
  for (size_t i = 0; i < min(a.size(), b.size()); i++) worst = max(worst, fabsf(a[i] - b[i]));
  CHECK(worst < 0.01f);
}

TEST(pitch_and_volume_routings_do_not_depend_on_the_block_size) {
  const auto song = makeSong(kSine, track(routing("note.pitch", "depth=\"50\" sides=\"two\"") + routing("track.volume", "depth=\"-9\"")),
                             source("shape=\"sine\" rows=\"1.5\""));
  const auto a = render(song, 1024), b = render(song, 171);
  float worst = 0.0f;
  for (size_t i = 0; i < min(a.size(), b.size()); i++) worst = max(worst, fabsf(a[i] - b[i]));
  CHECK(worst < 0.01f);
}

// A filter set past 3.5 is modulated as one at 3.5.
TEST(a_modulated_filter_is_held_below_ringing) {
  auto sound = [](const string & res, const string & depth) {
    return render(makeSong("<resonantFilter id=\"i1\" cut=\"2000\" res=\"" + res + "\"><oscillator type=\"saw\"/></resonantFilter>",
                           track(routing("resonantFilter.cutoff", "depth=\"" + depth + "\""))));
  };
  CHECK(sound("4", "-2") == sound("3.5", "-2"));
  CHECK(sound("4", "0") != sound("3.5", "0"));
}

namespace {

// A held sine with full pressure from row 8 (one second) on, and the note off at row 31.
Song pressedSong(const string & routings, const string & instrument = kSine, const string & sources = "") {
  static int counter = 0;
  const string path = scratch("modulation_pressed" + to_string(counter++) + ".xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"120\">"
                 << "<sources>" << sources << "</sources><instruments>" << instrument << "</instruments><tracks>" << track(routings) << "</tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-4\"/><note row=\"8\" velocity=\"255\"/>"
                 << "<note row=\"31\" value=\"OFF\"/></pattern></arrangement></song>\n";
  return loadFrom(path);
}

} // namespace

TEST(aftertouch_is_a_source_that_rests_at_nothing) {
  const auto plain = render(pressedSong(""));
  const auto quieter = render(pressedSong(pressed("track.volume", "-12")));
  CHECK_NEAR(level(quieter, 0.2, 0.8) - level(plain, 0.2, 0.8), 0.0, 0.1);
  CHECK_NEAR(level(quieter, 1.2, 1.8) - level(plain, 1.2, 1.8), -12.0, 0.2);
  // It adds to what a source of the list moves, on the same parameter.
  const string square = routing("track.volume", "depth=\"-6\"");
  const auto both = render(pressedSong(square + pressed("track.volume", "-6"), kSine, source("shape=\"square\" rows=\"64\"")));
  CHECK_NEAR(level(both, 0.2, 0.8) - level(plain, 0.2, 0.8), -6.0, 0.2);
  CHECK_NEAR(level(both, 1.2, 1.8) - level(plain, 1.2, 1.8), -12.0, 0.2);
}

TEST(aftertouch_moves_a_filter_the_same_at_any_block_size) {
  const auto dull = render(pressedSong("", kFilteredSaw));
  const auto song = pressedSong(pressed("resonantFilter.cutoff", "3"), kFilteredSaw);
  const auto a = render(song, 1024), b = render(song, 171);
  CHECK_NEAR(brightness(a, 0.2, 0.8), brightness(dull, 0.2, 0.8), 0.01 * brightness(dull, 0.2, 0.8));
  CHECK(brightness(a, 1.2, 1.8) > 1.5 * brightness(dull, 1.2, 1.8));
  float worst = 0.0f;
  for (size_t i = 0; i < min(a.size(), b.size()); i++) worst = max(worst, fabsf(a[i] - b[i]));
  // The filter steps its coefficients from where a block starts.
  CHECK(worst < 5e-3f);
}

TEST(aftertouch_moves_the_pitch) {
  const auto plain = render(pressedSong(""));
  const auto raised = render(pressedSong(pressed("note.pitch", "1200")));
  // An octave up crosses zero twice as often.
  auto crossings = [](const vector<float> & x, double from, double to) {
    int count = 0;
    for (auto i = static_cast<size_t>(from * kRate); i < static_cast<size_t>(to * kRate) && i + 1 < x.size(); i++)
      if ((x[i] < 0.0f) != (x[i + 1] < 0.0f)) count++;
    return static_cast<double>(count);
  };
  CHECK_NEAR(crossings(raised, 0.2, 0.8) / crossings(plain, 0.2, 0.8), 1.0, 0.02);
  CHECK_NEAR(crossings(raised, 1.2, 1.8) / crossings(plain, 1.2, 1.8), 2.0, 0.02);
}

TEST(aftertouch_does_not_move_a_filter_around_the_track) {
  const string around = "<resonantFilter cut=\"500\" res=\"1\">" + track("") + "</resonantFilter>";
  const string routed = "<resonantFilter cut=\"500\" res=\"1\">" + track(routing("resonantFilter.cutoff", "on=\"track\" depth=\"4\"", "aftertouch")) + "</resonantFilter>";
  CHECK(render(makeSong(kSaw, routed)) == render(makeSong(kSaw, around)));
  auto song = makeSong(kSaw, routed);
  const Routing aimed{"aftertouch", "resonantFilter.cutoff", true, 4.0f, false};
  CHECK(!routingtext::obstacle(song, firstTrack(song), aimed).empty());
}

namespace {

// A sine with one note from `from` to row 31.
Song noteAt(int from, const string & settings, const string & routings, int tempo = 120) {
  static int counter = 0;
  const string path = scratch("modulation_restart" + to_string(counter++) + ".xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<song temperament=\"12edo\" tempo=\"" << tempo << "\">"
                 << "<sources>" << source(settings) << "</sources><instruments>" << kSine << "</instruments><tracks>" << track(routings) << "</tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"" << from << "\" velocity=\"161\" value=\"C-4\"/><note row=\"31\" value=\"OFF\"/></pattern></arrangement></song>\n";
  return loadFrom(path);
}

const string kQuieter = routing("track.volume", "depth=\"-12\"");

} // namespace

TEST(an_lfo_in_hertz_keeps_its_time_at_any_tempo) {
  for (int tempo : {90, 120}) {
    const auto plain = render(noteAt(0, "shape=\"square\"", "", tempo));
    const auto x = render(noteAt(0, "shape=\"square\" rate=\"hertz\" hertz=\"1\"", kQuieter, tempo));
    CHECK_NEAR(level(x, 0.1, 0.4) - level(plain, 0.1, 0.4), -12.0, 0.2);
    CHECK_NEAR(level(x, 0.6, 0.9) - level(plain, 0.6, 0.9), 0.0, 0.2);
    CHECK_NEAR(level(x, 1.1, 1.4) - level(plain, 1.1, 1.4), -12.0, 0.2);
  }
}

// The note starts at 1.25 s, where the song's square of two seconds is in its second half.
TEST(an_lfo_that_restarts_counts_from_each_note) {
  const string square = "shape=\"square\" rows=\"16\"";
  const auto plain = render(noteAt(10, square, ""));
  const auto with_song = render(noteAt(10, square, kQuieter));
  const auto with_note = render(noteAt(10, square + " restart=\"note\"", kQuieter));
  CHECK_NEAR(level(with_song, 1.4, 1.9) - level(plain, 1.4, 1.9), 0.0, 0.2);
  CHECK_NEAR(level(with_note, 1.4, 1.9) - level(plain, 1.4, 1.9), -12.0, 0.2);
  CHECK_NEAR(level(with_note, 2.4, 2.9) - level(plain, 2.4, 2.9), 0.0, 0.2);
  const auto a = render(noteAt(10, square + " restart=\"note\"", kQuieter), 171);
  CHECK_NEAR(level(a, 1.4, 1.9), level(with_note, 1.4, 1.9), 0.05);
}

TEST(a_restarting_lfo_does_not_move_a_filter_around_the_track) {
  const string around = "<resonantFilter cut=\"500\" res=\"1\">" + track("") + "</resonantFilter>";
  const string routed = "<resonantFilter cut=\"500\" res=\"1\">" + track(routing("resonantFilter.cutoff", "on=\"track\" depth=\"4\"")) + "</resonantFilter>";
  const string restarting = source("shape=\"square\" restart=\"note\"");
  CHECK(render(makeSong(kSaw, routed, restarting)) == render(makeSong(kSaw, around, restarting)));
  auto song = makeSong(kSaw, routed, restarting);
  CHECK(!routingtext::obstacle(song, firstTrack(song), {"lfo1", "resonantFilter.cutoff", true, 4.0f, false}).empty());
}

TEST(rate_and_restart_are_saved_and_loaded) {
  auto song = noteAt(0, "rate=\"hertz\" hertz=\"6.5\" restart=\"note\"", "");
  const auto sources = song.getSources();
  CHECK(sources.size() == 1 && restartsWithNotes(sources[0].settings) && timedInSeconds(sources[0].settings));
  const string path = scratch("modulation_restart_saved.xml");
  CHECK(song.save(path));
  CHECK(loadFrom(path).getSources() == sources);
}
