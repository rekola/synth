#include "TestFramework.h"

#include "../src/model/Song.h"
#include "../src/model/ArrangementOps.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/PercussionTrack.h"
#include "../src/model/Group.h"
#include "../src/model/SampleTrack.h"
#include "../src/instruments/InstrumentProvider.h"
#include "../src/instruments/GenericInstrument.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/model/SampleContent.h"
#include "../src/audio/AudioBuffer.h"
#include "../src/ambisonic/ChannelConfiguration.h"

#include "../src/state/MemoryParameterSource.h"

#include <clocale>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifndef TESTS_SCRATCH_DIR
#define TESTS_SCRATCH_DIR "."
#endif

using namespace std;

namespace {

string readFile(const string & path) {
  ifstream in(path);
  ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

} // namespace

// Two ratios on one key of 53-EDO: each note's own correction is saved, so both come back as they were in a scale whose
// key has only one of them.
TEST(both_ratios_of_a_shared_key_are_saved) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_shared_key_scratch.xml").string();
  const Ratio ratios[] = {{15, 8}, {28, 15}, {15, 14}, {16, 15}};
  const int c5 = 5 * 53;
  Song song(Tuning::EDO53, c5);
  song.setScale(Scale::OTONAL);
  auto track_id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  std::vector<std::string> written;
  for (int i = 0; i < 4; i++) {
    Note note(c5 + ratios[i].steps(53), 100);
    note.setTuningCorrection(ratios[i].correctionCents(53));
    written.emplace_back(note.getFx());
    song.getArrangement().setNote(0, track_id, i, note);
  }
  song.save(scratch_path);
  CHECK(readFile(scratch_path).find("orrowed") == string::npos); // borrowing is no setting of a song

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO53);
  CHECK(reloaded.open(scratch_path, provider));
  auto notes = reloaded.getArrangement()->getNotes(0, reloaded.getPlayableTrackIds()[0]);
  CHECK(notes.size() == 4);
  for (std::size_t i = 0; i < notes.size() && i < 4; i++) {
    CHECK(notes[i].getValue() == c5 + ratios[i].steps(53));
    CHECK(notes[i].getFx() == written[i]);
  }
}

TEST(track_duration_glides_and_tuning_corrections_survive_save_load) {
  namespace fs = std::filesystem;
  auto path = (fs::path(TESTS_SCRATCH_DIR) / "song_glide_scratch.xml").string();
  Song song(Tuning::EDO53);
  auto id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  Note note(265, 100, 230);
  note.setTuningCorrection(-49.0);
  song.getArrangement().setNote(0, id, 0, note);
  song.getArrangement().setNote(1, id, 0, note);
  song.getArrangement().setCommand(0, id, Command("YG00"));
  song.getArrangement().setCommand(1, id, Command("YG83"));
  song.save(path);
  InstrumentProvider provider;
  Song loaded(Tuning::EDO53);
  CHECK(loaded.open(path, provider));
  const int track = loaded.getPlayableTrackIds()[0];
  for (int row = 0; row < 2; ++row) {
    const auto n = loaded.getArrangement()->getNotes(row, track)[0];
    CHECK(n.getTuningCorrectionCents() == -49.0);
    CHECK(n.getDelay() == 230);
    const auto command = loaded.getArrangement()->getCommand(row, track);
    CHECK(command.isDurationPitchGlide() && command.getDurationPitchGlideCode() == (row == 0 ? 0 : 131));
  }
}

// A <note>/<command> element's own "track" attribute is the only thing
// that survives a save/reload round trip if it names a track's raw
// internal id instead of a textual one - that id is just a runtime
// counter, reassigned fresh every time a Track object is constructed, so
// a reference to one is unresolvable the moment the file is reopened.
// Regression coverage for both halves of that: a track with an explicit
// textual id keeps being referenced by it, and a track with none gets one
// auto-assigned (Song::addTrack()) so its notes survive too.
TEST(note_round_trips_for_a_track_with_an_explicit_textual_id) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_note_textual_id_scratch.xml").string();

  // Tuning pinned explicitly (not the ambient default): this test is about
  // track-reference round-tripping, not tuning - a fixed tuning keeps the
  // expected raw note value below meaningful regardless of what the
  // default happens to be.
  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("chords");
  auto & track = song.addTrack(std::move(track_to_add));
  song.getArrangement();
  song.getArrangement().setNote(0, track.getInternalId(), 0, Note(60, 40));
  song.save(scratch_path);

  // The saved file must actually reference the track by its own textual
  // id, not a raw number - the literal, human-inspectable symptom the
  // bug this guards against was reported as.
  auto saved = readFile(scratch_path);
  CHECK(saved.find("track=\"chords\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("chords");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto notes = reloaded.getArrangement().getNotes(0, reloaded_track->getInternalId());
    CHECK(notes.size() == 1);
    if (notes.size() == 1) CHECK(notes[0].getValue() == 60);
  }

  fs::remove(scratch_path);
}

TEST(note_round_trips_for_a_track_with_no_explicit_id) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_note_auto_id_scratch.xml").string();

  // Tuning pinned explicitly - see the previous test's own comment.
  Song song(Tuning::EDO12);
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));
  CHECK(!track.getId().empty()); // addTrack() must have assigned one
  song.getArrangement();
  song.getArrangement().setNote(0, track.getInternalId(), 0, Note(60, 40));
  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  CHECK(reloaded.getMasterTrack().getChildren().size() == 1);
  auto & reloaded_track = *reloaded.getMasterTrack().getChildren()[0];
  CHECK(reloaded_track.getId() == track.getId());
  auto notes = reloaded.getArrangement().getNotes(0, reloaded_track.getInternalId());
  CHECK(notes.size() == 1);
  if (notes.size() == 1) CHECK(notes[0].getValue() == 60);

  fs::remove(scratch_path);
}

// Overwriting a row's only note with Note()'s undefined value is exactly
// what pasting a blank note-column selection does
// (PatternBlockOps::pastePatternBlockNotes) - Pattern::setNote() must drop
// the row from its sparse map rather than leave it holding nothing but
// that placeholder, since an undefined note's toString() text ("···")
// isn't parseable back by Note::stringToKey() on reload.
TEST(overwriting_a_note_with_an_undefined_value_leaves_no_stale_row_entry) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_undefined_note_scratch.xml").string();

  Song song;
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));
  song.getArrangement();
  auto arrangement = song.getArrangement();
  arrangement.setNote(6, track.getInternalId(), 0, Note(60, 40));
  arrangement.setNote(6, track.getInternalId(), 0, Note());
  CHECK(arrangement.getNotes(6, track.getInternalId()).empty());

  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("row=\"6\"") == string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider)); // must not crash/assert on reload

  fs::remove(scratch_path);
}

TEST(command_round_trips_for_a_track_with_an_explicit_textual_id) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_command_textual_id_scratch.xml").string();

  Song song;
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("bass");
  auto & track = song.addTrack(std::move(track_to_add));
  song.getArrangement();
  song.getArrangement().setCommand(0, track.getInternalId(), Command("0V40"));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("track=\"bass\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("bass");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto command = reloaded.getArrangement().getCommand(0, reloaded_track->getInternalId());
    CHECK(command.isDefined());
    CHECK(to_string(command) == "0V40");
  }

  fs::remove(scratch_path);
}

// A second command column writes an explicit column="1" attribute
// (matching <note column="...">'s own convention) - column 0 stays
// attribute-less, so every pre-existing song file (with at most one
// command per row) round-trips byte-for-byte unchanged.
TEST(command_multi_column_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_command_multi_column_scratch.xml").string();

  Song song;
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("bass");
  auto & track = song.addTrack(std::move(track_to_add));
  song.getArrangement();
  song.getArrangement().setCommand(0, track.getInternalId(), Command("0K05"));
  song.getArrangement().setCommand(0, track.getInternalId(), 1, Command("1V40"));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("column=\"1\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  // A reload's own internal ids aren't guaranteed to match the original
  // song's (command_round_trips_for_a_track_with_an_explicit_textual_id
  // above establishes the same "look it up by its stable textual id"
  // convention) - track.getInternalId() above is only ever valid against
  // `song`, never `reloaded`.
  auto reloaded_track = reloaded.getMasterTrack().getChildById("bass");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto reloaded_command_0 = reloaded.getArrangement().getCommand(0, reloaded_track->getInternalId(), 0);
    auto reloaded_command_1 = reloaded.getArrangement().getCommand(0, reloaded_track->getInternalId(), 1);
    CHECK(to_string(reloaded_command_0) == "0K05");
    CHECK(to_string(reloaded_command_1) == "1V40");
  }

  fs::remove(scratch_path);
}

TEST(current_track_id_defaults_unset_and_round_trips_through_a_plain_set) {
  Song song;
  CHECK(song.getCurrentTrackId() == -1);
  song.setCurrentTrackId(42);
  CHECK(song.getCurrentTrackId() == 42);
}

TEST(add_track_assigns_distinct_ids_to_multiple_id_less_tracks) {
  Song song;
  auto & a = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & b = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & c = song.addTrack(make_unique<InstrumentTrack>(0));

  CHECK(!a.getId().empty());
  CHECK(!b.getId().empty());
  CHECK(!c.getId().empty());
  CHECK(a.getId() != b.getId());
  CHECK(b.getId() != c.getId());
  CHECK(a.getId() != c.getId());
}

TEST(add_track_leaves_an_explicit_id_untouched) {
  Song song;
  auto track = make_unique<InstrumentTrack>(0);
  track->setId("melody");
  auto & added = song.addTrack(move(track));
  CHECK(added.getId() == "melody");
}

// id/from/name are three independent attributes on <instrument> - id is
// Track/SongObject's own pre-existing identifier (untouched by the from/name
// split), from is the taxonomy-path resolution target, and name is an
// optional user-assigned label, distinct from both. Regression coverage for
// the one case in the real song corpus where id and a genuine (would-be)
// label question actually meet: songs/songtest11.xml's harp instrument,
// which has an id but - like every instrument migrated from the old
// overloaded-name format - no name, since none ever existed to preserve.
TEST(instrument_id_from_and_name_round_trip_independently) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_instrument_id_from_name_scratch.xml").string();

  Song song;
  auto harp = make_unique<GenericInstrument>();
  harp->setId("harp");
  harp->setFrom("string.plucked.harp");
  // name left unset - the common post-migration case: no label was ever
  // authored, so none should be invented.
  song.addInstrument(move(harp));

  auto labeled = make_unique<GenericInstrument>();
  labeled->setFrom("piano.electric.tine");
  labeled->setName("Solo instrument");
  song.addInstrument(move(labeled));

  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(reloaded.getInstrumentPool().getInstruments().size() == 2);

  auto * reloaded_harp = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_harp != nullptr);
  if (reloaded_harp) {
    CHECK(reloaded_harp->getId() == "harp");
    CHECK(reloaded_harp->getFrom() == "string.plucked.harp");
    CHECK(reloaded_harp->getName().empty());
  }

  auto * reloaded_labeled = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[1].get());
  CHECK(reloaded_labeled != nullptr);
  if (reloaded_labeled) {
    CHECK(!reloaded_labeled->getId().empty()); // every pool entry gets an id, which tracks refer to it by
    CHECK(reloaded_labeled->getFrom() == "piano.electric.tine");
    CHECK(reloaded_labeled->getName() == "Solo instrument");
  }

  fs::remove(scratch_path);
}

// <generator> children - a recognized name round-trips keyed by its SF2
// generator id.
TEST(generator_override_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "generator_override_scratch.xml").string();

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.acoustic.grand");
  instrument->addGeneratorOverride(SF2Generator::InitialFilterFc, 9000.0f);
  song.addInstrument(move(instrument));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("name=\"initialFilterFc\"") != string::npos);
  CHECK(saved.find("value=\"9000") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(reloaded.getInstrumentPool().getInstruments().size() == 1);

  auto * reloaded_instrument = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_instrument != nullptr);
  if (reloaded_instrument) {
    auto & overrides = reloaded_instrument->getGeneratorOverrides();
    auto it = overrides.find(SF2Generator::InitialFilterFc);
    CHECK(it != overrides.end());
    if (it != overrides.end()) CHECK_NEAR(it->second, 9000.0f, 1e-5f);
    CHECK(reloaded_instrument->getUnknownGeneratorOverrides().empty());
  }

  fs::remove(scratch_path);
}

// A window toolkit sets the process locale; with a decimal comma a float
// must still be written and read as "1234.5".
TEST(floats_round_trip_through_the_song_file_under_a_comma_locale) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "float_locale_scratch.xml").string();

  std::string previous = std::setlocale(LC_ALL, nullptr);
  bool comma = false;
  for (const char * name : {"de_DE.UTF-8", "fa_IR.UTF-8", "fi_FI.UTF-8", "fr_FR.UTF-8", "sv_SE.UTF-8"}) {
    if (std::setlocale(LC_ALL, name) && std::localeconv()->decimal_point[0] != '.') {
      comma = true;
      break;
    }
  }
  if (!comma) std::fprintf(stderr, "  (no comma-decimal locale installed: the locale was the C one)\n");

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.acoustic.grand");
  instrument->addGeneratorOverride(SF2Generator::InitialFilterFc, 1234.5f);
  song.addInstrument(move(instrument));
  song.save(scratch_path);
  auto saved = readFile(scratch_path);

  InstrumentProvider provider;
  Song reloaded;
  bool opened = reloaded.open(scratch_path, provider);
  float value = 0.0f;
  if (opened) {
    auto * loaded = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
    if (loaded) {
      auto it = loaded->getGeneratorOverrides().find(SF2Generator::InitialFilterFc);
      if (it != loaded->getGeneratorOverrides().end()) value = it->second;
    }
  }

  MemoryParameterSource bag;
  bag.set("x", 0.25f);
  float bag_value = bag.get<float>("x", -1.0f);
  std::string bag_text = bag.get<std::string>("x");

  std::setlocale(LC_ALL, previous.c_str());
  fs::remove(scratch_path);

  CHECK(saved.find("value=\"1234.5\"") != string::npos);
  CHECK(opened);
  CHECK_NEAR(value, 1234.5f, 1e-5f);
  CHECK_NEAR(bag_value, 0.25f, 1e-6f);
  CHECK(bag_text == "0.25");
}

// A pool slot's own custom description (Instrument::getDescription(),
// OutlineView's own Song > Instruments Details panel override) round-trips
// independently of every other attribute, and stays absent when never
// authored (no empty description="" invented on save).
TEST(instrument_description_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "instrument_description_scratch.xml").string();

  Song song;
  auto described = make_unique<GenericInstrument>();
  described->setFrom("piano.acoustic.grand");
  described->setDescription("My own detuned upright, warmed up for track 3.");
  song.addInstrument(move(described));

  auto undescribed = make_unique<GenericInstrument>();
  undescribed->setFrom("string.plucked.harp");
  song.addInstrument(move(undescribed));

  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("description=") != string::npos);
  CHECK(saved.find("description=") == saved.rfind("description=")); // exactly one instance, on the described slot only

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(reloaded.getInstrumentPool().getInstruments().size() == 2);

  auto * reloaded_described = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_described != nullptr);
  if (reloaded_described) CHECK(reloaded_described->getDescription() == "My own detuned upright, warmed up for track 3.");

  auto * reloaded_undescribed = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[1].get());
  CHECK(reloaded_undescribed != nullptr);
  if (reloaded_undescribed) CHECK(reloaded_undescribed->getDescription().empty());

  fs::remove(scratch_path);
}

// An unrecognized <generator> name is preserved, unapplied, rather than
// rejecting the file or being silently dropped - see SF2GeneratorTable.h's
// own doc comment for why.
TEST(unknown_generator_name_is_preserved_unapplied_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "unknown_generator_scratch.xml").string();

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.acoustic.grand");
  instrument->addUnknownGeneratorOverride("totallyMadeUp", 5.0f);
  song.addInstrument(move(instrument));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("name=\"totallyMadeUp\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto * reloaded_instrument = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_instrument != nullptr);
  if (reloaded_instrument) {
    CHECK(reloaded_instrument->getGeneratorOverrides().empty());
    auto & unknown = reloaded_instrument->getUnknownGeneratorOverrides();
    CHECK(unknown.size() == 1);
    if (unknown.size() == 1) {
      CHECK(unknown[0].first == "totallyMadeUp");
      CHECK_NEAR(unknown[0].second, 5.0f, 1e-5f);
    }
  }

  fs::remove(scratch_path);
}

// An <instrument> with no <generator> children at all must round-trip with
// both override containers empty - the "no override" case the whole
// mechanism has to stay bit-identical for.
TEST(no_generator_children_means_no_overrides_after_round_trip) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "no_generator_scratch.xml").string();

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.acoustic.grand");
  song.addInstrument(move(instrument));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<generator") == string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  auto * reloaded_instrument = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_instrument != nullptr);
  if (reloaded_instrument) {
    CHECK(reloaded_instrument->getGeneratorOverrides().empty());
    CHECK(reloaded_instrument->getUnknownGeneratorOverrides().empty());
  }

  fs::remove(scratch_path);
}

TEST(volume_envelope_generator_overrides_round_trip_through_save_and_load) {
  // All 8 volume-envelope generator names/ids in one document - exercises
  // SF2GeneratorTable.h's lookup table end to end for every recognized
  // name beyond initialFilterFc (covered separately above).
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "volume_envelope_override_scratch.xml").string();

  const vector<pair<SF2Generator, float>> overrides = {
    { SF2Generator::DelayVolEnv, 100.0f },
    { SF2Generator::AttackVolEnv, 200.0f },
    { SF2Generator::HoldVolEnv, 300.0f },
    { SF2Generator::DecayVolEnv, 2400.0f },
    { SF2Generator::SustainVolEnv, 960.0f },
    { SF2Generator::ReleaseVolEnv, 1900.0f },
    { SF2Generator::KeynumToVolEnvHold, 80.0f },
    { SF2Generator::KeynumToVolEnvDecay, -80.0f },
  };

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.electric.tine");
  for (auto & [id, value] : overrides) instrument->addGeneratorOverride(id, value);
  song.addInstrument(move(instrument));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("name=\"delayVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"attackVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"holdVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"decayVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"sustainVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"releaseVolEnv\"") != string::npos);
  CHECK(saved.find("name=\"keynumToVolEnvHold\"") != string::npos);
  CHECK(saved.find("name=\"keynumToVolEnvDecay\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(reloaded.getInstrumentPool().getInstruments().size() == 1);

  auto * reloaded_instrument = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_instrument != nullptr);
  if (reloaded_instrument) {
    auto & round_tripped = reloaded_instrument->getGeneratorOverrides();
    CHECK(round_tripped.size() == overrides.size());
    for (auto & [id, value] : overrides) {
      auto it = round_tripped.find(id);
      CHECK(it != round_tripped.end());
      if (it != round_tripped.end()) CHECK_NEAR(it->second, value, 1e-5f);
    }
    CHECK(reloaded_instrument->getUnknownGeneratorOverrides().empty());
  }

  fs::remove(scratch_path);
}

TEST(recognized_and_unrecognized_generator_overrides_coexist_in_one_document) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "mixed_generator_scratch.xml").string();

  Song song;
  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("piano.electric.tine");
  instrument->addGeneratorOverride(SF2Generator::DecayVolEnv, 2400.0f);
  instrument->addUnknownGeneratorOverride("someFutureGenerator", 42.0f); // unrecognized
  song.addInstrument(move(instrument));
  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto * reloaded_instrument = dynamic_cast<GenericInstrument *>(reloaded.getInstrumentPool().getInstruments()[0].get());
  CHECK(reloaded_instrument != nullptr);
  if (reloaded_instrument) {
    auto & recognized = reloaded_instrument->getGeneratorOverrides();
    CHECK(recognized.size() == 1);
    auto it = recognized.find(SF2Generator::DecayVolEnv);
    CHECK(it != recognized.end());
    if (it != recognized.end()) CHECK_NEAR(it->second, 2400.0f, 1e-5f);

    auto & unknown = reloaded_instrument->getUnknownGeneratorOverrides();
    CHECK(unknown.size() == 1);
    if (unknown.size() == 1) {
      CHECK(unknown[0].first == "someFutureGenerator");
      CHECK_NEAR(unknown[0].second, 42.0f, 1e-5f);
    }
  }

  fs::remove(scratch_path);
}

TEST(get_tuning_for_track_is_percussion_for_percussion_control) {
  Song song(Tuning::EDO31);
  auto & track = song.addTrack(make_unique<PercussionTrack>());
  CHECK(song.getTuningForTrack(track) == Tuning::PERCUSSION);
}

TEST(get_tuning_for_track_is_the_songs_own_tuning_otherwise) {
  Song song(Tuning::EDO31);
  auto & track = song.addTrack(make_unique<InstrumentTrack>());
  CHECK(song.getTuningForTrack(track) == Tuning::EDO31);
}

// A fresh Song always has a master track (the master node is made by Song's
// constructor, so getMasterTrack() is never null) - not something that needs to be added, and not
// one of its own children, so it never shows up among getRootTrackIds()'s
// real, artist-authored tracks by way of getMasterTrack().getChildren().
TEST(a_fresh_song_has_a_master_track) {
  Song song;
  CHECK(song.getMasterTrack().getType() == TrackType::MASTER);
  CHECK(song.getMasterTrack().getChildren().empty());
  CHECK(song.getMasterTrack().getId() == "master");
  // Matches Track::defaultCollapsed()'s own EFFECT/MASTER default - there's
  // no per-track content worth showing at full width until the artist
  // actually uses the one effect-command column.
  CHECK(song.getMasterTrack().isCollapsed());
}

// The master is never itself parsed from a discrete XML element (see
// MasterTrack.h), so its own attributes - just "collapsed" today - have to
// round-trip through <tracks>'s own attributes instead, or an explicit
// setCollapsed(false) would silently revert to the type default on reload.
TEST(master_tracks_collapsed_state_round_trips_via_the_tracks_element) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_master_collapsed_scratch.xml").string();

  Song song;
  song.editTrack(song.getMasterTrack().getInternalId(), [](Track & master) { master.setCollapsed(false); });
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("collapsed=\"0\"") != string::npos || saved.find("collapsed=\"false\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(!reloaded.getMasterTrack().isCollapsed());

  fs::remove(scratch_path);
}

// removeTrack()'s own comment: the master is never anyone's child, so this
// can structurally never remove it.
TEST(remove_track_on_the_masters_own_id_is_a_no_op) {
  Song song;
  auto master_id = song.getMasterTrack().getInternalId();
  CHECK(!song.removeTrack(master_id));
  CHECK(song.getMasterTrack().getType() == TrackType::MASTER);
}

// getPlayableTrackIds() is what a Launchpad pad addresses (not
// getRootTrackIds(), which a note has no way to land on for the master's
// own trailing column - see Song.h's own comment on both).
TEST(playable_track_ids_excludes_the_master_but_root_track_ids_includes_it) {
  Song song;
  auto & a = song.addTrack(make_unique<InstrumentTrack>(0));
  auto master_id = song.getMasterTrack().getInternalId();

  auto root_ids = song.getRootTrackIds();
  CHECK(root_ids.size() == 2);
  CHECK(root_ids.back() == master_id);

  auto playable_ids = song.getPlayableTrackIds();
  CHECK(playable_ids == vector<int>{ a.getInternalId() });
}

// addTrack()'s after_track_id parameter - a new track lands next to
// whatever the artist has selected, not always at the very end.
TEST(add_track_with_no_after_id_still_appends_at_the_end) {
  Song song;
  auto & a = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & b = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & children = song.getMasterTrack().getChildren();
  CHECK(children.size() == 2);
  CHECK(children[0].get() == &a);
  CHECK(children[1].get() == &b);
}

TEST(add_track_after_a_top_level_sibling_inserts_right_after_it) {
  Song song;
  auto & a = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & c = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & b = song.addTrack(make_unique<InstrumentTrack>(0), a.getInternalId());

  auto & children = song.getMasterTrack().getChildren();
  CHECK(children.size() == 3);
  CHECK(children[0].get() == &a);
  CHECK(children[1].get() == &b);
  CHECK(children[2].get() == &c);
}

// Matches "add it under the parent of the current track" - a track
// selected inside a Group gets its new sibling inside that same Group,
// not promoted to a top-level child of the master.
TEST(add_track_after_a_track_nested_in_a_group_inserts_inside_that_group) {
  Song song;
  auto group_to_add = make_unique<Group>();
  auto & inner = group_to_add->addChild(make_unique<InstrumentTrack>(0));
  song.addTrack(std::move(group_to_add));

  auto & sibling = song.addTrack(make_unique<InstrumentTrack>(0), inner.getInternalId());

  CHECK(song.getMasterTrack().getChildren().size() == 1); // still just the group
  auto & group = *song.getMasterTrack().getChildren()[0];
  CHECK(group.getChildren().size() == 2);
  CHECK(group.getChildren()[0].get() == &inner);
  CHECK(group.getChildren()[1].get() == &sibling);
}

// A stale/unresolvable after_track_id (here, one that was never added at
// all) falls back to a plain append rather than silently dropping the
// new track.
TEST(add_track_after_an_unresolvable_id_falls_back_to_appending) {
  Song song;
  auto & a = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & b = song.addTrack(make_unique<InstrumentTrack>(0), 999999);

  auto & children = song.getMasterTrack().getChildren();
  CHECK(children.size() == 2);
  CHECK(children[0].get() == &a);
  CHECK(children[1].get() == &b);
}

TEST(add_track_after_a_sample_track_inserts_right_after_it) {
  Song song;
  auto & sample = song.addTrack(make_unique<SampleTrack>());
  auto & sibling = song.addTrack(make_unique<InstrumentTrack>(0), sample.getInternalId());

  auto & children = song.getMasterTrack().getChildren();
  CHECK(children.size() == 2);
  CHECK(children[0].get() == &sample);
  CHECK(children[1].get() == &sibling);
}

// The master is never itself parsed from a discrete XML element (see
// MasterTrack.h's own comment) - a saved song has no <master> element at
// all, and reloading rebuilds exactly one master with its real children
// underneath, the same as a freshly constructed Song would.
TEST(master_track_is_not_a_discrete_xml_element_and_survives_reload) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_master_track_scratch.xml").string();

  Song song;
  song.addTrack(make_unique<InstrumentTrack>(0));
  song.addTrack(make_unique<PercussionTrack>());
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<master") == string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  CHECK(reloaded.getMasterTrack().getType() == TrackType::MASTER);
  CHECK(reloaded.getMasterTrack().getChildren().size() == 2);

  fs::remove(scratch_path);
}

// Master's own effect-command Pattern is addressed by its reserved "master"
// id, same as any other track's textual id (trackReferenceText()/
// resolveTrackReference(), Song.cpp) - a <pattern track="master"> entry
// must resolve back to the same object after a reload.
TEST(master_tracks_own_command_round_trips_by_its_reserved_id) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_master_command_scratch.xml").string();

  Song song;
  song.getArrangement();
  song.getArrangement().setCommand(0, song.getMasterTrack().getInternalId(), Command("0V40"));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("track=\"master\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto command = reloaded.getArrangement().getCommand(0, reloaded.getMasterTrack().getInternalId());
  CHECK(command.isDefined());

  fs::remove(scratch_path);
}

TEST(a_fresh_song_has_no_clips_for_any_track) {
  Song song;
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));
  CHECK(song.getClips(track.getInternalId()).empty());
  CHECK(song.getClips(-1).empty()); // an id that resolves to nothing at all
}

TEST(added_clips_are_grouped_by_track_in_the_order_added) {
  Song song;
  auto & drums = song.addTrack(make_unique<InstrumentTrack>(0));
  auto & bass = song.addTrack(make_unique<InstrumentTrack>(1));

  Clip fill(drums.getInternalId());
  fill.getLeafPattern().setNote(0, 0, Note(36, 100));
  song.addClip(std::move(fill)).setName("fill");

  Clip groove(drums.getInternalId());
  song.addClip(std::move(groove)).setName("groove");

  Clip walk(bass.getInternalId());
  song.addClip(std::move(walk)).setName("walk");

  auto drum_clips = song.getClips(drums.getInternalId());
  CHECK(drum_clips.size() == 2);
  if (drum_clips.size() == 2) {
    CHECK(drum_clips[0].getName() == "fill");
    CHECK(drum_clips[1].getName() == "groove");
  }

  auto bass_clips = song.getClips(bass.getInternalId());
  CHECK(bass_clips.size() == 1);
  if (bass_clips.size() == 1) CHECK(bass_clips[0].getName() == "walk");
}

// The write side omits <clips> entirely when the song has no clips (the
// same "default/empty state stores nothing" rule storeBusConfig() already
// follows) - most songs never use this feature, so a spurious empty
// element on every one of them would just be diff noise.
TEST(save_omits_the_clips_element_entirely_when_there_are_no_clips) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_no_clips_scratch.xml").string();

  Song song;
  song.addTrack(make_unique<InstrumentTrack>(0));
  song.getArrangement();
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<clips") == string::npos);

  fs::remove(scratch_path);
}

TEST(clip_round_trips_its_name_length_notes_and_command_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_clip_scratch.xml").string();

  // Tuning pinned explicitly - see note_round_trips_for_a_track_with_an_
  // explicit_textual_id's own comment.
  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("drums");
  auto & track = song.addTrack(std::move(track_to_add));

  Clip fill(track.getInternalId());
  fill.getLeafPattern().setNote(0, 0, Note(60, 100));
  fill.getLeafPattern().setNote(4, 0, Note(64, 90));
  fill.getLeafPattern().setCommand(2, Command("ZB04"));
  fill.setName("fill");
  fill.setLength(8);
  song.addClip(std::move(fill));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<clips>") != string::npos);
  CHECK(saved.find("track=\"drums\"") != string::npos);
  CHECK(saved.find("name=\"fill\"") != string::npos);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("drums");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 1);
    if (clips.size() == 1) {
      auto clip = clips[0];
      CHECK(clip.getName() == "fill");
      CHECK(clip.getLength() == 8);
      CHECK(clip.getLeafPattern().getNote(0, 0).getValue() == 60);
      CHECK(clip.getLeafPattern().getNote(4, 0).getValue() == 64);
      CHECK(clip.getLeafPattern().getCommand(2).isDefined());
    }
  }

  fs::remove(scratch_path);
}

// A clip with no name at all (the attribute itself omitted, not just
// empty) must still round-trip cleanly rather than erroring or picking up
// a stray value from a neighboring attribute.
TEST(a_clip_with_no_name_round_trips_with_an_empty_one) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_clip_no_name_scratch.xml").string();

  Song song;
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("drums");
  auto & track = song.addTrack(std::move(track_to_add));

  Clip p(track.getInternalId());
  p.getLeafPattern().setNote(0, 0, Note(60, 100));
  song.addClip(std::move(p));
  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("drums");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 1);
    if (clips.size() == 1) CHECK(clips[0].getName().empty());
  }

  fs::remove(scratch_path);
}

// A clip is unconnected to the arrangement - it must not leak into, or be
// confused with, the track's own inline Pattern.
TEST(clips_are_independent_of_the_arrangements_inline_pattern) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_clip_vs_scene_scratch.xml").string();

  // Tuning pinned explicitly - see note_round_trips_for_a_track_with_an_
  // explicit_textual_id's own comment.
  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("drums");
  auto & track = song.addTrack(std::move(track_to_add));
  song.getArrangement();
  song.getArrangement().setNote(0, track.getInternalId(), 0, Note(48, 100));

  Clip clip(track.getInternalId());
  clip.getLeafPattern().setNote(0, 0, Note(60, 100));
  song.addClip(std::move(clip)).setName("fill");
  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("drums");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    // The arrangement's own note is untouched by the clip.
    auto scene_notes = reloaded.getArrangement().getNotes(0, reloaded_track->getInternalId());
    CHECK(scene_notes.size() == 1);
    if (scene_notes.size() == 1) CHECK(scene_notes[0].getValue() == 48);

    // The clip is untouched by the arrangement's own note.
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 1);
    if (clips.size() == 1) CHECK(clips[0].getLeafPattern().getNote(0, 0).getValue() == 60);
  }

  fs::remove(scratch_path);
}

// The arrangement layer's own instance events - a real clip reference and
// an explicit stop, round-tripped through the same <arrangement> a <pattern>
// already lives in.
TEST(instance_events_round_trip_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_instance_events_scratch.xml").string();

  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("drums");
  auto & track = song.addTrack(std::move(track_to_add));
  Clip clip(track.getInternalId());
  clip.getLeafPattern(); // the mutable overload creates it - see Clip.h's own comment on why every real clip needs one
  auto clip_id = song.addClip(move(clip)).getId();
  auto arrangement = song.getArrangement();
  arrangement.setInstance(track.getInternalId(), 0, clip_id);
  arrangement.setInstance(track.getInternalId(), 16, "OFF");
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<instances") == string::npos);
  CHECK(saved.find("<instance track=\"drums\" row=\"0\" clip=\"" + clip_id + "\"/>") != string::npos);
  CHECK(saved.find("<instance track=\"drums\" row=\"16\"/>") != string::npos); // a stop has no clip
  CHECK(saved.find("OFF") == string::npos);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("drums");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto reloaded_scene = reloaded.getArrangement();
    CHECK(reloaded_scene.getInstance(reloaded_track->getInternalId(), 0) == clip_id);
    CHECK(reloaded_scene.getInstance(reloaded_track->getInternalId(), 16) == "OFF");
    // The clip's own id survived the round trip too, so the instance
    // above still resolves to a real clip, not a dangling reference.
    CHECK(resolveInstanceAt(reloaded, reloaded_track->getInternalId(), 0).clip_index == 0);
  }

  fs::remove(scratch_path);
}

// A SampleTrack clip's own audio round-trips through save/load as a
// sidecar .wav plus a <sample file="..."> reference - Song::save()
// writes the buffer out and points the XML at it; Song::open() reads it
// back via loadMonoSample(), never resampling either way (Clip's own
// getNativeSampleRate() is what's actually checked, not just that the
// frame count matches).
TEST(sample_clip_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_scratch.xml").string();
  auto scratch_samples_dir = fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_scratch.samples";

  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<SampleTrack>();
  track_to_add->setId("vox");
  auto & track = song.addTrack(std::move(track_to_add));

  constexpr int kFrames = 8;
  auto buffer = make_shared<AudioBuffer>(1, kFrames);
  auto data = buffer->getChannelData(0);
  for (int i = 0; i < kFrames; i++) data[i] = static_cast<float>(i) / kFrames - 0.5f;

  Clip clip(track.getInternalId());
  auto & content = clip.getSampleContent();
  content.setBuffer(buffer);
  content.setNativeSampleRate(48000);
  content.setInPoint(0.01f);
  content.setOutPoint(0.02f);
  content.setOriginalTempo(120);
  clip.setName("Take 1");
  auto clip_id = song.addClip(move(clip)).getId();
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<sample ") != string::npos);
  CHECK(saved.find("file=\"") != string::npos);
  CHECK(saved.find("<pattern") == string::npos); // a sample clip has no note content to write
  CHECK(fs::is_directory(scratch_samples_dir));
  CHECK(fs::exists(scratch_samples_dir / (clip_id + ".wav")));

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("vox");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 1);
    if (clips.size() == 1) {
      auto & reloaded_content = clips[0].getSampleContent();
      CHECK(reloaded_content.getBuffer() != nullptr);
      CHECK(reloaded_content.getNativeSampleRate() == 48000);
      CHECK_NEAR(reloaded_content.getInPoint(), 0.01f, 1e-5f);
      CHECK_NEAR(reloaded_content.getOutPoint(), 0.02f, 1e-5f);
      CHECK(reloaded_content.getOriginalTempo() == 120);
      if (reloaded_content.getBuffer()) {
        CHECK(reloaded_content.getBuffer()->numberOfFrames() == kFrames);
        auto reloaded_data = reloaded_content.getBuffer()->getChannelData(0);
        for (int i = 0; i < kFrames; i++) CHECK_NEAR(reloaded_data[i], data[i], 1e-5f);
      }
    }
  }

  fs::remove(scratch_path);
  fs::remove_all(scratch_samples_dir);
}

// An overdubbed SampleTrack clip - more than one SampleContent layer
// (Clip.h's own sample_layers_ comment) - round-trips as one <sample>
// child per layer, each with its own sidecar .wav (sampleSidecarPath()'s
// own suffix-per-layer-index scheme), in the same take order they were
// recorded.
TEST(multi_layer_sample_clip_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_multilayer_scratch.xml").string();
  auto scratch_samples_dir = fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_multilayer_scratch.samples";

  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<SampleTrack>();
  track_to_add->setId("vox");
  auto & track = song.addTrack(std::move(track_to_add));

  constexpr int kFrames = 8;
  auto buildBuffer = [kFrames](float value) {
    auto buffer = make_shared<AudioBuffer>(1, kFrames);
    auto data = buffer->getChannelData(0);
    for (int i = 0; i < kFrames; i++) data[i] = value;
    return buffer;
  };

  Clip clip(track.getInternalId());
  auto & layer0 = clip.getSampleContent();
  layer0.setBuffer(buildBuffer(0.25f));
  layer0.setNativeSampleRate(48000);
  auto & layer1 = clip.addSampleLayer();
  layer1.setBuffer(buildBuffer(0.5f));
  layer1.setNativeSampleRate(48000);
  clip.setName("Take 1");
  auto clip_id = song.addClip(move(clip)).getId();
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  // Two <sample> elements, not one - both layers actually got written.
  size_t sample_count = 0;
  for (size_t pos = saved.find("<sample "); pos != string::npos; pos = saved.find("<sample ", pos + 1)) sample_count++;
  CHECK(sample_count == 2);
  CHECK(fs::exists(scratch_samples_dir / (clip_id + ".wav"))); // layer 0 - plain, suffix-less name
  CHECK(fs::exists(scratch_samples_dir / (clip_id + "_2.wav"))); // layer 1

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("vox");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 1);
    if (clips.size() == 1) {
      auto layers = clips[0].getSampleLayers();
      CHECK(layers.size() == 2);
      if (layers.size() == 2) {
        CHECK(layers[0].getBuffer() != nullptr);
        CHECK(layers[1].getBuffer() != nullptr);
        if (layers[0].getBuffer()) CHECK_NEAR(layers[0].getBuffer()->getChannelData(0)[0], 0.25f, 1e-5f);
        if (layers[1].getBuffer()) CHECK_NEAR(layers[1].getBuffer()->getChannelData(0)[0], 0.5f, 1e-5f);
      }
    }
  }

  fs::remove(scratch_path);
  fs::remove_all(scratch_samples_dir);
}

// A SampleTrack's own background bed (Arrangement::getOrCreateSampleBackgroundContent(),
// written by mergeClipToBackground()) round-trips through save/load the
// same way a real clip's own audio does - a sidecar .wav plus a
// <sampleBackground file="..."> reference in the <arrangement>.
TEST(sample_background_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_sample_background_scratch.xml").string();
  auto scratch_samples_dir = fs::path(TESTS_SCRATCH_DIR) / "song_sample_background_scratch.samples";

  Song song;
  song.setTimeSignature(TimeSignature{1, 4});
  auto track_to_add = make_unique<SampleTrack>();
  track_to_add->setId("bed");
  auto & track = song.addTrack(std::move(track_to_add));

  constexpr int kSourceFrames = 50;
  auto buffer = make_shared<AudioBuffer>(1, kSourceFrames);
  auto data = buffer->getChannelData(0);
  for (int i = 0; i < kSourceFrames; i++) data[i] = static_cast<float>(i) / kSourceFrames - 0.5f;

  Clip sample_clip(track.getInternalId());
  sample_clip.setLength(2);
  sample_clip.setLooping(false);
  sample_clip.getSampleContent().setBuffer(buffer);
  sample_clip.getSampleContent().setNativeSampleRate(44100); // real clips always have one by the time they're playable
  song.addClip(move(sample_clip)); // index 0

  auto arrangement = song.getArrangement();
  placeClipInstance(song, track.getInternalId(), 0, 0);

  ChannelConfiguration channel_config;
  CHECK(mergeClipToBackground(song, track.getInternalId(), 0, channel_config) == true);
  CHECK(arrangement.getSampleBackgroundContent(track.getInternalId()) != nullptr);

  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<sampleBackground ") != string::npos);
  CHECK(fs::is_directory(scratch_samples_dir));

  InstrumentProvider provider;
  Song reloaded;
  CHECK(reloaded.open(scratch_path, provider));

  auto reloaded_track = reloaded.getMasterTrack().getChildById("bed");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto reloaded_scene = reloaded.getArrangement();
    auto * reloaded_content = reloaded_scene.getSampleBackgroundContent(reloaded_track->getInternalId());
    CHECK(reloaded_content != nullptr);
    if (reloaded_content) {
      CHECK(reloaded_content->getBuffer() != nullptr);
      if (reloaded_content->getBuffer()) {
        for (int i = 0; i < kSourceFrames; i++) CHECK_NEAR(reloaded_content->getBuffer()->getChannelData(0)[i], data[i], 1e-5f);
      }
    }
  }

  fs::remove(scratch_path);
  fs::remove_all(scratch_samples_dir);
}

// SampleContent::storeParameters()'s in/out trim points use the same
// omit-when-default ParameterSource::set() convention as everything else
// here - a clip nobody ever trimmed shouldn't accumulate in="0" out="0"
// noise, and a genuinely trimmed one must still round-trip exactly.
TEST(sample_clip_trim_points_are_omitted_from_xml_when_left_at_their_default) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_default_trim_scratch.xml").string();
  auto scratch_samples_dir = fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_default_trim_scratch.samples";

  Song song(Tuning::EDO12);
  auto & track = song.addTrack(make_unique<SampleTrack>());
  auto buffer = make_shared<AudioBuffer>(1, 4);
  Clip clip(track.getInternalId());
  clip.getSampleContent().setBuffer(buffer); // in/out left at their 0.0f defaults
  clip.getSampleContent().setNativeSampleRate(48000);
  song.addClip(move(clip));
  CHECK(song.save(scratch_path));

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<sample ") != string::npos);
  CHECK(saved.find("in=\"") == string::npos);
  CHECK(saved.find("out=\"") == string::npos);

  fs::remove(scratch_path);
  fs::remove_all(scratch_samples_dir);
}

// Deleting a sample clip is purely in-memory (deleteClip()'s own
// contract - nothing on disk changes as a side effect of an edit); its
// sidecar .wav only actually disappears once the song is saved again,
// the same moment every other edit here is already expected to wait for
// before touching disk. Song::save() sweeps it as an orphan then, since
// it no longer corresponds to any live clip.
TEST(deleting_a_sample_clip_only_removes_its_sidecar_file_on_next_save) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_delete_scratch.xml").string();
  auto scratch_samples_dir = fs::path(TESTS_SCRATCH_DIR) / "song_sample_clip_delete_scratch.samples";

  Song song(Tuning::EDO12);
  auto & track = song.addTrack(make_unique<SampleTrack>());
  auto buffer = make_shared<AudioBuffer>(1, 4);
  Clip clip(track.getInternalId());
  clip.getSampleContent().setBuffer(buffer);
  clip.getSampleContent().setNativeSampleRate(48000);
  auto clip_id = song.addClip(move(clip)).getId();
  CHECK(song.save(scratch_path));
  auto sidecar_path = scratch_samples_dir / (clip_id + ".wav");
  CHECK(fs::exists(sidecar_path));

  deleteClip(song, track.getInternalId(), 0);
  // A fresh, id-less filler in place (Song::ensureClipAt()'s own "hole"
  // state) - not removed outright, since holes are allowed and every
  // other track's own scene rows are indexed against this same list.
  CHECK(song.getClips(track.getInternalId()).size() == 1);
  CHECK(song.getClips(track.getInternalId())[0].isEmpty());
  CHECK(fs::exists(sidecar_path)); // still there - deleteClip() never touches disk

  const auto saved_xml = readFile(scratch_path);
  const auto saved_audio = readFile(sidecar_path.string());
  Clip bad_take(track.getInternalId());
  bad_take.getSampleContent().setBuffer(buffer);
  bad_take.getSampleContent().setNativeSampleRate(0);
  song.addClip(std::move(bad_take));
  string error;
  CHECK(!song.save(scratch_path, &error));
  CHECK(!error.empty());
  CHECK(readFile(scratch_path) == saved_xml);
  CHECK(readFile(sidecar_path.string()) == saved_audio);

  auto clips = song.getClips(track.getInternalId());
  deleteClip(song, track.getInternalId(), static_cast<int>(clips.size()) - 1);
  CHECK(song.save(scratch_path));
  CHECK(!fs::exists(sidecar_path)); // swept as an orphan on the next save

  fs::remove(scratch_path);
  fs::remove_all(scratch_samples_dir);
}

// The write side omits <instance> for a track with no instance events -
// same "default/empty state stores nothing" rule storeBusConfig()/the
// clip pool already follow.
TEST(save_omits_instances_when_the_arrangement_has_none) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_no_instances_scratch.xml").string();

  Song song;
  song.addTrack(make_unique<InstrumentTrack>(0));
  song.save(scratch_path);

  auto saved = readFile(scratch_path);
  CHECK(saved.find("<instance") == string::npos);

  fs::remove(scratch_path);
}

// Song::removeInstrument() (OutlineView.cpp's own Delete action on a pool
// Instruments row) - erasing a pool slot shifts every later slot's own
// index down by one, so every InstrumentTrack::instrument_id_ in the tree
// has to be reindexed against that shift, not just the pool vector
// itself. Three tracks pointing at three different pool slots (below,
// at, and above the one being removed) exercise all three outcomes at
// once.
TEST(remove_instrument_reindexes_every_instrument_track_in_the_tree) {
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));   // index 0
  song.addInstrument(make_unique<Oscillator>(WaveformType::SQUARE)); // index 1 - the one that gets removed
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));    // index 2

  auto below_id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto at_id = song.addTrack(make_unique<InstrumentTrack>(1)).getInternalId();
  auto above_id = song.addTrack(make_unique<InstrumentTrack>(2)).getInternalId();

  song.removeInstrument(1);

  // Editing replaces a track's object, so look each one up again.
  auto & below = *song.getMasterTrack().getChildByInternalId(below_id);
  auto & at = *song.getMasterTrack().getChildByInternalId(at_id);
  auto & above = *song.getMasterTrack().getChildByInternalId(above_id);

  CHECK(song.getInstrumentPool().getInstruments().size() == 2);
  // Untouched - it never pointed past the removed slot.
  CHECK(dynamic_cast<const InstrumentTrack &>(below).getInstrumentId() == 0);
  // Was pointing exactly at the removed slot - invalidated (getByIndex()'s
  // own "nothing authored" sentinel), not left dangling at a now-different
  // instrument.
  CHECK(dynamic_cast<const InstrumentTrack &>(at).getInstrumentId() == -1);
  // Was pointing past the removed slot - decremented by one, so it still
  // resolves to the same real instrument (formerly index 2, now index 1).
  CHECK(dynamic_cast<const InstrumentTrack &>(above).getInstrumentId() == 1);
}

// A nested track (inside a Group) must be reindexed too - the walk isn't
// scoped to root tracks only the way removeTrack()'s own id-based lookup
// can be.
TEST(remove_instrument_reindexes_a_nested_instrument_track_too) {
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));  // index 0 - removed
  song.addInstrument(make_unique<Oscillator>(WaveformType::SQUARE)); // index 1

  auto group = make_unique<Group>();
  auto & nested = group->addChild(make_unique<InstrumentTrack>(1));
  song.addTrack(move(group));

  auto nested_id = nested.getInternalId();

  song.removeInstrument(0);

  CHECK(song.getInstrumentPool().getInstruments().size() == 1);
  CHECK(dynamic_cast<const InstrumentTrack &>(*song.getMasterTrack().getChildByInternalId(nested_id)).getInstrumentId() == 0);
}

// An out-of-range index is a no-op, not a crash or a silent erase of the
// wrong slot.
TEST(remove_instrument_with_an_out_of_range_index_is_a_no_op) {
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));

  song.removeInstrument(5);
  song.removeInstrument(-1);

  CHECK(song.getInstrumentPool().getInstruments().size() == 1);
}

// The transport's musical position: bar.beat.sixteenth, all 1-based, a
// row being a sixteenth and a bar getRowsPerBar() rows.
TEST(song_formats_a_row_as_bar_beat_sixteenth) {
  Song song;
  song.setTimeSignature(TimeSignature{4, 4}); // 4/4
  CHECK(song.formatPosition(0) == "1.1.1");
  CHECK(song.formatPosition(5) == "1.2.2");
  CHECK(song.formatPosition(15) == "1.4.4");
  CHECK(song.formatPosition(16) == "2.1.1");
  song.setTimeSignature(TimeSignature{3, 4}); // 3/4
  CHECK(song.formatPosition(11) == "1.3.4");
  CHECK(song.formatPosition(12) == "2.1.1");
  CHECK(song.formatPosition(30) == "3.2.3");
}

TEST(an_empty_name_removes_a_locator) {
  Song song(Tuning::EDO12);
  song.setLocator(32, "chorus");
  song.setLocator(0, "intro");
  song.setLocator(16, "verse");
  song.setLocator(16, "");
  CHECK(song.getLocators().size() == 2);
  CHECK(song.getLocator(16).empty());
}

TEST(locators_round_trip_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_locators_scratch.xml").string();

  Song song(Tuning::EDO12);
  song.getArrangement();
  song.setLocator(0, "intro");
  song.setLocator(37, "Am7 & <b>");
  song.save(scratch_path);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(reloaded.getLocators().size() == 2);
  CHECK(reloaded.getLocator(0) == "intro");
  CHECK(reloaded.getLocator(37) == "Am7 & <b>");

  fs::remove(scratch_path);
}

TEST(arrangement_length_is_where_its_content_ends_in_whole_bars) {
  Song song(Tuning::EDO12);
  song.setTimeSignature(TimeSignature{1, 4});
  CHECK(song.getArrangementLength() == 0);
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));
  auto track_id = track.getInternalId();
  song.getArrangement().setNote(5, track_id, 0, Note(60, 100));
  CHECK(song.getArrangementLength() == 8); // row 5 is in the second bar
  Clip clip(track_id);
  clip.setLength(6);
  song.addClip(move(clip));
  placeClipInstance(song, track_id, 8, 0);
  CHECK(song.getArrangementLength() == 16); // the clip's one pass reaches row 13
  placeStopInstance(song, track_id, 20);
  CHECK(song.getArrangementLength() == 20); // nothing plays on a stop's own row
  song.setLocator(21, "end");
  CHECK(song.getArrangementLength() == 24);
}

TEST(arrangement_rows_clamp_to_what_the_arrangement_addresses) {
  CHECK(Song::clampArrangementRow(-3) == 0);
  CHECK(Song::clampArrangementRow(17) == 17);
  CHECK(Song::clampArrangementRow(Song::kMaxArrangementRows) == Song::kMaxArrangementRows - 1);
}

// An empty slot's missing stop button round-trips on its placeholder
// <clip>; a slot with one writes nothing extra.
TEST(an_empty_slots_stop_button_round_trips_through_save_and_load) {
  namespace fs = std::filesystem;
  auto scratch_path = (fs::path(TESTS_SCRATCH_DIR) / "song_stop_button_scratch.xml").string();

  Song song(Tuning::EDO12);
  auto track_to_add = make_unique<InstrumentTrack>(0);
  track_to_add->setId("keys");
  auto & track = song.addTrack(std::move(track_to_add));
  song.ensureClipAt(track.getInternalId(), 1).setStopButton(false);
  song.save(scratch_path);
  auto saved = readFile(scratch_path);
  CHECK(saved.find("stop=\"false\"") != string::npos);
  CHECK(saved.find("stop=\"true\"") == string::npos);

  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));
  auto reloaded_track = reloaded.getMasterTrack().getChildById("keys");
  CHECK(reloaded_track != nullptr);
  if (reloaded_track) {
    auto clips = reloaded.getClips(reloaded_track->getInternalId());
    CHECK(clips.size() == 2);
    if (clips.size() == 2) CHECK(clips[0].hasStopButton() && !clips[1].hasStopButton());
  }
  fs::remove(scratch_path);
}

TEST(c_flat_note_name_round_trips_with_its_own_octave_number) {
  for (auto tuning : {Tuning::EDO31}) {
    auto c_flat = Note("C♭5", tuning, 100, 0);
    auto b_natural = Note("B-4", tuning, 100, 0);
    CHECK(c_flat.getValue() == b_natural.getValue() + 1);
    CHECK(c_flat.toString(tuning) == "C♭5");
    CHECK(Note(c_flat.toString(tuning), tuning, 100, 0).getValue() == c_flat.getValue());
  }
}

// 53-EDO spells notes in just intonation: the natural notes are the just
// major scale, a sharp or flat is 25:24 (3 steps), an arrow a syntonic comma
// (1 step), and a double sharp or flat 35:32 (7 steps), as in 31-EDO.
TEST(note_names_53edo_spell_just_intonation) {
  auto steps = [](const char * name) { return Note::stringToKey(Tuning::EDO53, name) - Note::stringToKey(Tuning::EDO53, "C4"); };
  CHECK(steps("D4") == 9);                 // 9:8
  CHECK(steps("E4") == 17);                // 5:4
  CHECK(steps("A4") == 39);                // 5:3
  CHECK(steps("A↑4") - steps("D4") == 31); // the fifth above D is A raised by a comma
  CHECK(steps("C♯4") == 3);
  CHECK(steps("C𝄪4") == 7);
  CHECK(steps("Cx4") == steps("C𝄪4"));
  CHECK(steps("Ebb4") == steps("E𝄫4"));
  CHECK(steps("D♯4") == 12); // 7:6
  CHECK(steps("E𝄫4") == 10); // 8:7
  CHECK(steps("A♯↑4") == 43); // 7:4
  CHECK(steps("B𝄫4") == 41); // 12:7
  CHECK(steps("D↓4") == 8);  // 10:9
  CHECK(steps("B♭4") == 45); // 9:5
  CHECK(steps("B♭↓4") == 44); // 16:9
  // The meantone tunings have no comma step: the arrows are ignored there.
  for (auto tuning : {Tuning::EDO12, Tuning::EDO31}) {
    CHECK(Note::stringToKey(tuning, "A↑4") == Note::stringToKey(tuning, "A4"));
    CHECK(Note::stringToKey(tuning, "A♯↑4") == Note::stringToKey(tuning, "A♯4"));
    CHECK(Note::stringToKey(tuning, "E♭↓4") == Note::stringToKey(tuning, "E♭4"));
  }
}

TEST(an_arrow_may_follow_a_sharp_or_a_flat) {
  // One 53-EDO step up or down from the accidental; every other tuning ignores it.
  auto key = [](Tuning tuning, const char * name) { return Note::stringToKey(tuning, name) - Note::stringToKey(tuning, "C4"); };
  CHECK(key(Tuning::EDO53, "A♯↑4") == 43);
  CHECK(key(Tuning::EDO53, "B♭↓4") == 44);
  CHECK(key(Tuning::EDO53, "D♭↓4") == 5);
  CHECK(key(Tuning::EDO53, "A♯↓4") == 41);
  CHECK(key(Tuning::EDO53, "A♭↑4") == 37);
  CHECK(key(Tuning::EDO31, "A♯↑4") == 25);
  CHECK(key(Tuning::EDO31, "B♭↓4") == 26);
  CHECK(key(Tuning::EDO31, "D♭↓4") == 3);
  for (auto tuning : {Tuning::EDO12, Tuning::EDO31}) {
    for (auto name : {"A♯", "B♭", "D♭", "B", "F"}) {
      for (auto arrow : {"↑", "↓"}) {
        CHECK(key(tuning, (std::string(name) + arrow + "4").c_str()) == key(tuning, (std::string(name) + "4").c_str()));
      }
    }
  }
  // After a natural, as before.
  CHECK(key(Tuning::EDO53, "B↑4") == 49);
  CHECK(key(Tuning::EDO53, "B↓4") == 47);
}

TEST(note_names_round_trip_for_every_value_in_every_tuning) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO24, Tuning::EDO31, Tuning::EDO53}) {
    for (int v = 60; v < 400; ++v) {
      Note n(v, 100);
      CHECK(Note(n.toString(tuning), tuning, 100, 0).getValue() == v);
    }
  }
}

// Every letter of 24-EDO with every accidental: a quarter tone is one step, a semitone two.
TEST(note_names_24edo_are_quarter_tones) {
  const std::pair<const char *, int> letters[] = {{"C", 0}, {"D", 4}, {"E", 8}, {"F", 10}, {"G", 14}, {"A", 18}, {"B", 22}};
  const std::pair<const char *, int> accidentals[] = {{"-", 0}, {"", 0}, {"♮", 0}, {"𝄲", 1}, {"+", 1}, {"♯", 2}, {"#", 2}, {"𝄳", -1}, {"d", -1}, {"♭", -2}, {"b", -2}};
  for (int octave = 0; octave <= 9; octave++) {
    for (auto & [letter, step] : letters) {
      for (auto & [accidental, change] : accidentals) {
        const auto name = std::string(letter) + accidental + std::to_string(octave);
        const int value = Note::stringToKey(Tuning::EDO24, name);
        CHECK(value == (octave + 1) * 24 + step + change);
        // The same pitch as the semitones and quarter tones it is made of.
        CHECK_NEAR(getFrequencyFor(Tuning::EDO24, value), 440.0f * std::exp2(static_cast<float>(value - (5 * 24 + 18)) / 24.0f), 0.01f);
      }
    }
  }
}

// A file names its tuning by the steps of the octave. One it can't be read in is refused: in another tuning every note would be wrong.
TEST(a_file_names_its_tuning_and_an_unknown_one_is_refused) {
  namespace fs = std::filesystem;
  const auto path = (fs::path(TESTS_SCRATCH_DIR) / "song_tuning_scratch.xml").string();
  InstrumentProvider provider;
  for (auto [tuning, name] : {pair(Tuning::EDO12, "12edo"), pair(Tuning::EDO24, "24edo"), pair(Tuning::EDO31, "31edo"), pair(Tuning::EDO53, "53edo")}) {
    CHECK(to_string(tuning) == name);
    Song song(tuning, 5 * edoStepsFor(tuning) + 2);
    CHECK(song.save(path));
    Song loaded;
    CHECK(loaded.open(path, provider));
    CHECK(loaded.getTuning() == tuning);
    CHECK(loaded.getKey() == song.getKey());
  }
  auto written = [&](const std::string & attributes) {
    ofstream(path) << "<?xml version=\"1.0\"?><song" << attributes << "/>";
    return path;
  };
  for (std::string name : {"19edo", "41edo"}) {
    Song song(Tuning::EDO12);
    std::string error;
    CHECK(!song.open(written(" temperament=\"" + name + "\""), provider, &error));
    CHECK(error.find(name) != std::string::npos);
    CHECK(song.getTuning() == Tuning::EDO12);
  }
  Song unnamed(Tuning::EDO12);
  CHECK(unnamed.open(written(""), provider));
  CHECK(unnamed.getTuning() == Tuning::EDO53);
  fs::remove(path);
}

// A track names its instrument by the instrument's id, so listing the pool in
// a different order in the file doesn't repoint it.
TEST(a_track_finds_its_instrument_by_id_wherever_the_pool_lists_it) {
  namespace fs = std::filesystem;
  auto path = (fs::path(TESTS_SCRATCH_DIR) / "song_instrument_by_id_scratch.xml").string();
  {
    ofstream out(path);
    out << "<?xml version=\"1.0\"?><song temperament=\"12edo\">"
           "<instruments><oscillator id=\"lead\" type=\"saw\"/><oscillator id=\"pad\" type=\"sine\"/></instruments>"
           "<tracks><track id=\"t\" instrument=\"pad\"/></tracks></song>";
  }
  InstrumentProvider provider;
  Song song;
  CHECK(song.open(path, provider));
  auto & track = dynamic_cast<const InstrumentTrack &>(*song.getMasterTrack().getChildById("t"));
  CHECK(track.getInstrumentId() == 1); // "pad" is the second entry
  CHECK(song.getInstrumentPool().getInstrument(track.getInstrumentId()).getId() == "pad");

  // Saved, the track still says "pad" - not a position.
  song.save(path);
  auto saved = readFile(path);
  CHECK(saved.find("instrument=\"pad\"") != string::npos);
  CHECK(saved.find("<instrument>") == string::npos);

  // Removing the first entry shifts the pool; the saved reference follows it.
  song.removeInstrument(0);
  song.save(path);
  Song reloaded;
  CHECK(reloaded.open(path, provider));
  auto & reloaded_track = dynamic_cast<const InstrumentTrack &>(*reloaded.getMasterTrack().getChildById("t"));
  CHECK(reloaded_track.getInstrumentId() == 0);
  CHECK(reloaded.getInstrumentPool().getInstrument(0).getId() == "pad");
  fs::remove(path);
}

// The last playable track cannot be removed, alone or inside a group: the
// editor needs one to stand on.
TEST(removing_the_last_playable_track_is_refused) {
  Song song;
  auto group = song.addTrack(std::make_unique<Group>()).getInternalId();
  for (auto id : song.getPlayableTrackIds()) song.removeTrack(id);
  song.addTrack(std::make_unique<InstrumentTrack>(0));
  for (auto id : song.getPlayableTrackIds()) song.removeTrack(id);
  CHECK(song.getPlayableTrackIds().size() == 1);
  CHECK(!song.removeTrack(song.getPlayableTrackIds()[0]));
  CHECK(song.removeTrack(group)); // an empty group may go
  CHECK(song.getPlayableTrackIds().size() == 1);
}

// A file without tracks opens with one.
TEST(opening_a_song_without_tracks_gives_it_one) {
  InstrumentProvider provider;
  Song song(Tuning::EDO12);
  CHECK(song.open(std::string(TESTS_FIXTURES_DIR) + "/terminal_ui_no_tracks.xml", provider));
  CHECK(song.getPlayableTrackIds().size() == 1);
}

TEST(song_limiter_is_on_by_default_and_survives_a_save) {
  auto scratch_path = (std::filesystem::path(TESTS_SCRATCH_DIR) / "song_limiter_scratch.xml").string();
  Song song(Tuning::EDO12);
  CHECK(song.getLimiter());
  {
    Song::Edit edit(song, "limiter");
    song.setLimiter(false);
  }
  song.save(scratch_path);
  InstrumentProvider provider;
  Song reloaded(Tuning::EDO12);
  CHECK(reloaded.open(scratch_path, provider));
  CHECK(!reloaded.getLimiter());
}
