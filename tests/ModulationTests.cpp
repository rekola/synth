#include "TestFramework.h"
#include "Sf2LayersFixture.h"

#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/audio/OfflineRenderer.h"
#include "../src/instruments/InstrumentProvider.h"
#include "../src/model/Clip.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/Modulator.h"
#include "../src/model/Song.h"
#include "../src/state/ModulationCurve.h"
#include "../src/state/SongState.h"
#include "../src/ui/ModulationSettings.h"

#include <cmath>
#include <fstream>
#include <string>
#include <vector>

using namespace std;
using Shape = dsp::LfoSettings::Shape;

namespace {

constexpr int kRate = 44100;
// At 120 BPM a row is an eighth of a second.
constexpr double kRowsPerSecond = 8.0;

dsp::LfoSettings lfo(Shape shape, float depth, bool two_sided = false, float rows = 16.0f, float phase = 0.0f) {
  return {shape, rows, depth, two_sided, phase};
}

string scratch(const string & name) { return string(TESTS_SCRATCH_DIR) + "/" + name; }

Song loadFrom(const string & path) {
  InstrumentProvider provider;
  Song song;
  CHECK(song.open(path, provider));
  return song;
}

// One note held through 32 rows. `tracks` is what <tracks> holds, with the
// track of id 0 somewhere in it.
Song makeSong(const string & instrument, const string & tracks) {
  static int counter = 0;
  const string path = scratch("modulation" + to_string(counter++) + ".xml");
  ofstream(path) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                 << "<song temperament=\"12edo\" tempo=\"120\">\n"
                 << "  <instruments>" << instrument << "</instruments>\n"
                 << "  <tracks>" << tracks << "</tracks>\n"
                 << "  <arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-3\"/>"
                 << "<note row=\"31\" value=\"OFF\"/></pattern></arrangement>\n"
                 << "</song>\n";
  return loadFrom(path);
}

const string kSaw = "<oscillator id=\"i1\" type=\"saw\"/>";
const string kFilteredSaw = "<resonantFilter id=\"i1\" cut=\"4000\" res=\"1\"><oscillator type=\"saw\"/></resonantFilter>";

string track(const string & modulator) { return "<track id=\"0\" instrument=\"i1\">" + modulator + "</track>"; }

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

const string kSquare = "<lfo target=\"resonantFilter.cutoff\" shape=\"square\" rows=\"16\" depth=\"-4\"/>";

} // namespace

TEST(lfo_shapes_sides_and_phase) {
  auto at = [](const dsp::LfoSettings & s, double rows) { return dsp::lfoValue(s, rows, kRowsPerSecond); };
  CHECK_NEAR(at(lfo(Shape::SINE, 2, true), 4), 2.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, 2, true), 12), -2.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, -2), 4), -2.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, -2), 0), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::TRIANGLE, 1, true), 2), 0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::TRIANGLE, 1, true), 12), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SAW_UP, 1, true), 4), -0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SAW_DOWN, 1, true), 4), 0.5f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SQUARE, 1, true), 4), 1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SQUARE, 1, true), 12), -1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, 1, true, 16, 90), 0), 1.0f, 1e-5f);
  CHECK_NEAR(at(lfo(Shape::SINE, 1, true, 16, 90), 16), 1.0f, 1e-5f);
  // A jump takes a while, and no cycle is faster than the limit.
  for (auto shape : {Shape::SQUARE, Shape::SAW_UP, Shape::SAW_DOWN}) {
    double previous = at(lfo(shape, 1, true), 15.9);
    for (double rows = 15.9; rows < 16.2; rows += 0.001 * kRowsPerSecond) {
      const double value = at(lfo(shape, 1, true), rows);
      CHECK(fabs(value - previous) < 0.5);
      previous = value;
    }
  }
  CHECK_NEAR(dsp::lfoCyclesPerRow(lfo(Shape::SINE, 1, true, 0.001f), kRowsPerSecond) * kRowsPerSecond, dsp::kMaxLfoHertz, 1e-9);
}

TEST(an_lfo_curve_follows_the_rows_not_the_blocks) {
  const ChannelConfiguration config(kRate, 1);
  const int row_samples = config.getSampleInterval(120);
  const auto settings = lfo(Shape::SINE, 2, true, 8);
  // The curve from row `first` on, over `rows` rows, rendered in blocks of `block`.
  auto run = [&](int first, int rows, int block) {
    RenderContext context(config);
    context.setBpm(120);
    for (int r = 0; r < rows; r++) context.addRowStart(r * row_samples, r * row_samples, first + r, first + r, row_samples);
    ModulationCurve curve(kRate);
    curve.set(&settings);
    vector<float> out;
    for (int done = 0; done < rows * row_samples; done += block) {
      const int frames = min(block, rows * row_samples - done);
      const float * values = curve.render(frames, context, 1);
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

TEST(an_lfo_is_saved_loaded_and_undone) {
  auto song = makeSong(kFilteredSaw, track(""));
  const int id = song.getMasterTrack().getChildren()[0]->getInternalId();
  auto modulator = [&] { return dynamic_cast<const InstrumentTrack &>(*song.getMasterTrack().getChildByInternalId(id)).getModulator(); };
  CHECK(!modulator());
  CHECK(!song.setTrackModulator(id, nullopt));

  Modulator set;
  set.target = kResonantFilterCutoff.name;
  set.lfo = lfo(Shape::TRIANGLE, -1.5f, true, 1.5f, 90);
  CHECK(song.setTrackModulator(id, set));
  CHECK(modulator() && *modulator() == set);

  const string path = scratch("modulation_saved.xml");
  CHECK(song.save(path));
  auto loaded = loadFrom(path);
  auto loaded_modulator = dynamic_cast<const InstrumentTrack &>(*loaded.getMasterTrack().getChildren()[0]).getModulator();
  CHECK(loaded_modulator && *loaded_modulator == set);

  CHECK(song.undo());
  CHECK(!modulator());
  CHECK(song.redo());
  CHECK(modulator() && *modulator() == set);
  CHECK(song.setTrackModulator(id, nullopt));
  CHECK(!modulator());
}

TEST(what_an_lfo_can_move_is_what_the_instrument_has) {
  auto names = [](const Song & song) {
    vector<string> out;
    const int id = song.getMasterTrack().getChildren()[0]->getInternalId();
    int leaf = id;
    if (song.getMasterTrack().getChildren()[0]->getChildren().size()) leaf = song.getMasterTrack().getChildren()[0]->getChildren()[0]->getInternalId();
    for (auto & choice : modulationChoices(song.getMasterTrack(), leaf, song.getInstrumentPool()))
      out.push_back(string(choice.parameter->name) + (choice.around_track ? " around" : ""));
    return out;
  };
  CHECK(names(makeSong(kSaw, track(""))).empty());
  CHECK(names(makeSong(kFilteredSaw, track(""))) == vector<string>{"resonantFilter.cutoff"});
  CHECK(names(makeSong("<envelope id=\"i1\"><fm index=\"2\"/></envelope>", track(""))) == vector<string>{"fm.index"});
  CHECK(names(makeSong(kSaw, "<resonantFilter cut=\"500\">" + track("") + "</resonantFilter>")) == vector<string>{"resonantFilter.cutoff around"});
}

TEST(an_lfo_moves_the_filter_in_each_voice) { checkDarkThenBright(makeSong(kFilteredSaw, track(kSquare))); }

TEST(an_lfo_moves_the_filter_around_its_track) {
  const string modulator = "<lfo target=\"resonantFilter.cutoff\" on=\"track\" shape=\"square\" rows=\"16\" depth=\"-4\"/>";
  checkDarkThenBright(makeSong(kSaw, "<resonantFilter cut=\"4000\" res=\"1\">" + track(modulator) + "</resonantFilter>"));
}

TEST(an_lfo_moves_the_modulation_index_the_same_at_any_block_size) {
  const auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", track("<lfo target=\"fm.index\" shape=\"square\" rows=\"16\" depth=\"-4\"/>"));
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
                 << "<instruments><instrument id=\"i1\" from=\"native:SynthTest Layers\"/></instruments>"
                 << "<tracks>" << track("<lfo target=\"soundfont.cutoff\" shape=\"square\" rows=\"16\" depth=\"-7\"/>") << "</tracks>"
                 << "<arrangement><pattern track=\"0\"><note row=\"0\" velocity=\"161\" value=\"C-4\"/><note row=\"31\" value=\"OFF\"/></pattern></arrangement></song>\n";
  Song song;
  CHECK(song.open(path, provider));
  const auto x = render(song);
  CHECK(brightness(x, 0.2, 0.8) < 0.7 * brightness(x, 1.2, 1.8));
}

TEST(an_lfo_with_no_depth_or_no_parameter_leaves_the_sound_as_it_was) {
  const auto plain = render(makeSong(kFilteredSaw, track("")));
  for (auto modulator : {"<lfo target=\"resonantFilter.cutoff\"/>", "<lfo target=\"fm.index\" depth=\"-4\"/>", "<lfo target=\"nothing\" depth=\"-4\"/>"}) {
    const auto with = render(makeSong(kFilteredSaw, track(modulator)));
    CHECK(with == plain);
  }
}

#ifdef SYNTH_TESTS_HAVE_UI // modulationsettings is in synth_ui
TEST(the_lfo_form_gives_the_track_what_it_says) {
  using namespace modulationsettings;
  auto song = makeSong(kFilteredSaw, track(""));
  const int id = song.getMasterTrack().getChildren()[0]->getInternalId();
  auto fields = fieldsFor(song, id);
  CHECK(fields.size() == kFieldCount);
  vector<string> values;
  for (auto & field : fields) values.push_back(field.initial);
  values[RATE] = "3/2";
  values[DEPTH] = "-1,5";
  CHECK(check(values).empty());
  apply(song, id, values);
  auto modulator = dynamic_cast<const InstrumentTrack &>(*song.getMasterTrack().getChildByInternalId(id)).getModulator();
  CHECK(modulator && modulator->lfo.rows == 1.5f && modulator->lfo.depth == -1.5f && modulator->target == "resonantFilter.cutoff");
  CHECK(describe(song, id).find("Resonant filter cutoff") != string::npos);
  values[RATE] = "0";
  CHECK(!check(values).empty());
  CHECK(fieldsFor(makeSong(kSaw, track("")), id).empty());
}
#endif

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
  const auto modulator = track("<lfo target=\"fm.index\" rows=\"6\" depth=\"-4\" sides=\"two\"/>");
  auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", modulator);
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
    Modulator modulator;
    modulator.target = kResonantFilterCutoff.name;
    modulator.lfo = lfo(Shape::SINE, -5, false, 4);
    modulator.lfo.phase = 90;
    CHECK(song.setTrackModulator(song.getMasterTrack().getChildren()[0]->getInternalId(), modulator));
  };
  for (int ahead : {0, 1024}) {
    auto plain = makeSong(kFilteredSaw, track("")), changed = makeSong(kFilteredSaw, track(""));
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
    auto song = makeSong("<fm id=\"i1\" index=\"4\"/>", track("<lfo target=\"fm.index\" shape=\"square\" rows=\"16\" depth=\"-4\"/>"));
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
