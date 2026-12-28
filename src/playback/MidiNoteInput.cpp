#include "MidiNoteInput.h"

#include "../Controller.h"
#include "../model/ChordStack.h"
#include "../model/Tuning.h"
#include "../model/Note.h"
#include "../model/PatternBlockOps.h"
#include "../model/Song.h"

#include "PlaybackControlEvent.h"

#include <algorithm>
#include <cmath>

using namespace std;

namespace {

// A MIDI note's key for the chord player, clear of the display's key ids and the pads'.
constexpr int kChordKeyBase = 0x6000000;

// The song-tuning note nearest in pitch to a 12-EDO MIDI note number.
int nearestNoteValue(Tuning tuning, int midi_note) {
  const int steps = edoStepsFor(tuning);
  if (!steps || tuning == Tuning::EDO12) return midi_note;
  return referenceNoteFor(tuning) + static_cast<int>(lround((midi_note - 69) * steps / 12.0));
}

} // namespace

int
MidiNoteInput::freeColumn(int track_id) const {
  int column = 0;
  while (any_of(held_.begin(), held_.end(), [&](auto & kv) { return kv.second.track_id == track_id && kv.second.column == column; })) {
    column++;
  }
  return column;
}

vector<int>
MidiNoteInput::heldTrackIds() const {
  vector<int> ids;
  for (auto & [ note, held ] : held_) {
    if (find(ids.begin(), ids.end(), held.track_id) == ids.end()) ids.push_back(held.track_id);
  }
  return ids;
}

bool
MidiNoteInput::handle(const MidiEvent & ev, Controller & controller, int track_id, const Options & options, const TargetResolver & resolve) {
  auto & queue = controller.getPlaybackEventQueue();
  auto & song = controller.getSong();
  auto buffer = controller.getCurrentSongName();

  // Channel-wide, not tied to a note (ev.getNote() is unused). A group track sounds nothing: its stack does.
  if (ev.getType() == MidiEvent::CHANNEL_PRESSURE) {
    auto stack = ChordStack::of(song, track_id);
    for (auto id : stack ? stack->children() : std::vector<int>{track_id}) {
      queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::CHANNEL_PRESSURE, buffer, id, ev.getVelocity()));
    }
    return false;
  }
  // A note to be written goes to one track, never to a group.
  if (options.write) track_id = ChordStack::leadOf(song, track_id);

  auto held_it = held_.find(ev.getNote());
  auto current_delay = options.delay;
  bool is_off = ev.getType() == MidiEvent::NOTE_OFF || (ev.getType() == MidiEvent::NOTE_ON && ev.getVelocity() == 0);

  if (is_off) {
    if (held_it == held_.end()) return false;
    // Released on the track it was played on, even if the selection moved.
    auto held = held_it->second;
    held_.erase(held_it);
    {
      const auto cell = noteColumnOf(song, held.track_id, held.column);
      controller.endNotePressure(cell.first, cell.second);
      if (ChordStack::of(song, held.track_id)) {
        for (auto [t, c] : controller.chordPlayer().soundingCells(kChordKeyBase + ev.getNote())) controller.endNotePressure(t, c);
      }
    }
    if (controller.chordPlayer().holds(kChordKeyBase + ev.getNote())) {
      controller.chordPlayer().release(kChordKeyBase + ev.getNote());
      return false;
    }
    controller.sendNoteEvent(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_NOTE, buffer, held.track_id, held.column));
    if (!options.write) return false;
    auto target = resolve(held.track_id);
    if (!controller.ownsNoteColumn(held.track_id, held.column, held.owner) || !Controller::takesOff(target.pattern->getNote(target.effective_row, held.column))) return false;
    target.pattern->setNote(target.effective_row, held.column, Note::off(constants::NEUTRAL_VELOCITY, current_delay));
    return true;
  }

  const int target_id = ev.getType() == MidiEvent::NOTE_ON || held_it == held_.end() ? track_id : held_it->second.track_id;
  const auto * track = song.getMasterTrack().getChildByInternalId(target_id);
  if (!track) return false;
  int note_value = nearestNoteValue(song.getTuningForTrack(*track), ev.getNote());

  if (ev.getType() == MidiEvent::NOTE_ON) {
    // A repeated note-on for a held note retriggers its own voice slot.
    int column = held_it != held_.end() ? held_it->second.column : freeColumn(track_id);
    held_[ev.getNote()] = { column, track_id };
    {
      const auto cell = noteColumnOf(song, track_id, column);
      controller.endNotePressure(cell.first, cell.second);
    }
    // Not written, with a wide chord width: the keys played together are completed to a chord.
    if (!options.write && track->getType() != TrackType::PERCUSSION_CONTROL && controller.chordPlayer().completes(track_id)) {
      controller.chordPlayer().press(kChordKeyBase + ev.getNote(), track_id, column, note_value, std::nullopt, true, false, true); // no Shift on a MIDI key: its chord is the Alto
      return false;
    }
    if (controller.isMonitoring(track_id)) {
      controller.sendNoteEvent(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, track_id, column, note_value, velocity::from7(ev.getVelocity())));
    }
    if (!options.write) return false;
    auto target = resolve(track_id);
    Song::Edit edit(song, "enter note", Song::Edit::Kind::CONTENT);
    Note note(note_value, velocity::from7(ev.getVelocity()), current_delay);
    tuneNewNote(song, track_id, note);
    target.pattern->setNote(target.effective_row, column, note);
    const auto owner = controller.newNoteOwner();
    controller.claimNoteColumn(track_id, column, owner);
    held_[ev.getNote()].owner = owner;
    return true;
  }

  // NOTE_PRESSURE
  if (held_it == held_.end()) return false;
  const int held_track_id = held_it->second.track_id;
  // A stack's note sounds in the children's columns, not in the group's.
  std::vector<std::pair<int, int>> cells;
  if (ChordStack::of(song, held_track_id) && controller.chordPlayer().holds(kChordKeyBase + ev.getNote())) {
    cells = controller.chordPlayer().soundingCells(kChordKeyBase + ev.getNote());
  } else {
    cells.push_back(noteColumnOf(song, held_track_id, held_it->second.column));
  }
  if (cells.empty()) return false;
  auto row = controller.getPlaybackInfo().getAbsolutePosition();
  auto transport_row = [&controller]() {
    auto & info = controller.getPlaybackInfo();
    return info.isPlaying() ? info.getAbsolutePosition() : -1;
  };
  Song::Edit edit(song, "note pressure", Song::Edit::Kind::CONTENT);
  for (auto [cell_track, cell_column] : cells) {
    Controller::PressureWriter write_row;
    if (options.pressure_follows_transport) {
      write_row = [&controller, cell_track, cell_column](int r, short p) { controller.applyNotePressure(r, cell_track, cell_column, p, 0); };
    }
    auto pressure = controller.notePressure(row, cell_track, cell_column, static_cast<short>(velocity::from7(ev.getVelocity())), current_delay, write_row, transport_row);
    queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::NOTE_PRESSURE, buffer, cell_track, cell_column, note_value, pressure));
  }
  if (!options.pressure_follows_transport) {
    edit.discard();
    return false;
  }
  return true;
}
