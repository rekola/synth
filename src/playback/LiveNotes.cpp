#include "LiveNotes.h"

#include "PlaybackControlEvent.h"

namespace {
constexpr int kPoolColumn = -1; // the one voice of a pool instrument's preview
}

void LiveNotes::strike(int track_id, int column, int value, std::optional<double> correction, std::optional<std::size_t> degree) {
  if (sounding_.empty()) chords_++;
  sounding_[{track_id, column}] = {track_id, value, correction};
  struck_.clear();
  for (auto & [at, note] : sounding_) struck_.push_back(note);
  strikes_++;
  chord_degree_ = degree;
  last_track_ = track_id;
}

void LiveNotes::apply(const PlaybackControlEvent & event, std::optional<std::size_t> degree) {
  const int p1 = event.getParameter1(), p2 = event.getParameter2(), p3 = event.getParameter3();
  auto endTrack = [&](int track_id) { std::erase_if(sounding_, [&](const auto & entry) { return entry.first.first == track_id; }); };
  switch (event.getType()) {
    case PlaybackControlEvent::PLAY_NOTE:
    case PlaybackControlEvent::GLIDE_NOTE:
      // Track ids are one buffer's own.
      if (buffer_ != event.getBufferName()) {
        sounding_.clear();
        buffer_ = event.getBufferName();
      }
      strike(p1, p2, p3, event.getTuningCorrection(), degree);
      break;
    case PlaybackControlEvent::STOP_NOTE:
      if (buffer_ == event.getBufferName()) sounding_.erase({p1, p2});
      break;
    case PlaybackControlEvent::STOP_ALL_NOTES:
      if (buffer_ == event.getBufferName()) endTrack(p1);
      break;
    case PlaybackControlEvent::PREVIEW_COLUMN_NOTE:
      strike(kPreview, p3, p1, event.getTuningCorrection(), degree);
      break;
    case PlaybackControlEvent::PREVIEW_COLUMN_GLIDE:
      strike(kPreview, p1, p2, event.getTuningCorrection(), degree);
      break;
    case PlaybackControlEvent::PREVIEW_COLUMN_STOP:
      sounding_.erase({kPreview, p1});
      break;
    case PlaybackControlEvent::PREVIEW_POOL_NOTE:
      strike(kPreview, kPoolColumn, p2, event.getTuningCorrection(), degree);
      break;
    case PlaybackControlEvent::PREVIEW_STOP:
      endTrack(kPreview);
      break;
    default:
      break;
  }
}
