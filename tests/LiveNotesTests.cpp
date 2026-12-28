#include "TestFramework.h"

#include "../src/playback/LiveNotes.h"
#include "../src/playback/PlaybackControlEvent.h"

#include <vector>

namespace {
using Event = PlaybackControlEvent;

std::vector<int> struck(const LiveNotes & notes) {
  std::vector<int> out;
  for (auto & note : notes.lastStruck()) out.push_back(note.value);
  return out;
}
} // namespace

TEST(live_notes_keep_the_chord_last_struck_after_its_release) {
  LiveNotes notes;
  notes.apply(Event(Event::PLAY_NOTE, "a", 1, 0, 60, 100));
  Event tuned(Event::PLAY_NOTE, "a", 1, 1, 64, 100);
  tuned.setTuningCorrection(-14.0);
  notes.apply(tuned);
  CHECK((struck(notes) == std::vector{60, 64}));
  CHECK(notes.lastStruck()[1].correction == std::optional(-14.0));
  CHECK(notes.strikes() == 2);
  CHECK(notes.chords() == 1);
  notes.apply(Event(Event::STOP_NOTE, "a", 1, 0));
  notes.apply(Event(Event::STOP_ALL_NOTES, "a", 1));
  CHECK((struck(notes) == std::vector{60, 64}));
  CHECK(notes.strikes() == 2);
  notes.apply(Event(Event::PLAY_NOTE, "a", 2, 0, 67, 100));
  CHECK((struck(notes) == std::vector{67}));
  CHECK(notes.chords() == 2);
  CHECK(notes.lastTrack() == 2);
}

TEST(live_notes_of_another_buffer_end_those_before) {
  LiveNotes notes;
  notes.apply(Event(Event::PLAY_NOTE, "a", 1, 0, 60, 100));
  notes.apply(Event(Event::PLAY_NOTE, "b", 1, 1, 64, 100));
  CHECK((struck(notes) == std::vector{64}));
}

TEST(live_notes_know_a_preview_and_a_glide) {
  LiveNotes notes;
  notes.apply(Event(Event::PREVIEW_COLUMN_NOTE, "piano", 60, 100, 0));
  notes.apply(Event(Event::PREVIEW_COLUMN_NOTE, "piano", 64, 100, 1));
  notes.apply(Event(Event::PREVIEW_COLUMN_GLIDE, "", 1, 65, 1));
  CHECK((struck(notes) == std::vector{60, 65}));
  CHECK(notes.lastTrack() == LiveNotes::kPreview);
  notes.apply(Event(Event::PREVIEW_STOP));
  notes.apply(Event(Event::PREVIEW_POOL_NOTE, "", 3, 70, 100));
  CHECK((struck(notes) == std::vector{70}));
}

TEST(live_notes_know_the_degree_of_the_chord_until_a_note_without_one) {
  LiveNotes notes;
  notes.apply(Event(Event::PLAY_NOTE, "a", 1, 0, 60, 100), 3);
  CHECK(notes.chordDegree() == std::optional<std::size_t>(3));
  notes.apply(Event(Event::STOP_NOTE, "a", 1, 0));
  CHECK(notes.chordDegree() == std::optional<std::size_t>(3));
  notes.apply(Event(Event::PLAY_NOTE, "a", 1, 0, 62, 100));
  CHECK(!notes.chordDegree());
}
