#include "RoutingText.h"

#include "../effects/ResonantFilter.h"
#include "../instruments/FM.h"
#include "../model/RoutingTargets.h"
#include "../model/Song.h"
#include "../util/FloatText.h"
#include "Glyphs.h"

#include <fmt/core.h>

namespace routingtext {

std::string targetName(const Routing & routing) {
  const auto parameter = findRoutingTarget(routing.target);
  return std::string(parameter ? parameter->label : routing.target.c_str()) + (routing.around_track ? " (around the track)" : "");
}

std::string describe(const Routing & routing, bool from_instrument) {
  const auto parameter = findRoutingTarget(routing.target);
  return fmt::format("{}{} {} {}, {} {}", sourceName(routing.source), from_instrument ? " (inst)" : "", glyph::kRoutedTo, targetName(routing), float_text::format(routing.depth), routingDepthUnit(parameter ? parameter->offset : ParameterDescriptor::Offset::OCTAVES));
}

std::string obstacle(const Song & song, int track_id, const Routing & routing) {
  const bool pressure = routing.source == kAftertouchSource;
  if (pressure && routing.around_track) return "Aftertouch is each note's own: it does not move a filter around the track";
  const SongSource * source = nullptr;
  for (auto & candidate : song.getSources())
    if (candidate.id() == routing.source) source = &candidate;
  if (!source && !pressure) return "No such source: the routing does nothing";
  const auto targets = routingTargets(song.getMasterTrack(), track_id, song.getInstrumentPool());
  const auto target = findTarget(targets, routing);
  if (!target) return "Not on this track: the routing does nothing";
  for (auto node : target->nodes) {
    if (auto filter = dynamic_cast<const ResonantFilter *>(node)) {
      if (filter->get_cut_max() <= 0.0f) return "The filter's cutoff is 0 Hz: it cannot be opened";
      if (filter->get_cut_min() <= 0.0f) return "The cutoff is 0 Hz while the filter's envelope is at rest: it cannot be opened then";
      if (filter->get_res() > 3.5f) return "While routed to, the filter's resonance is held at 3.5";
    } else if (auto fm = dynamic_cast<const FM *>(node)) {
      if (fm->getIndex() <= 0.0f) return "The modulation index is 0: there is nothing to multiply";
    }
  }
  if (source && routing.around_track && restartsWithNotes(source->settings)) return "It restarts with each note: it does not move a filter around the track";
  if (auto lfo = source ? std::get_if<dsp::LfoSettings>(&source->settings) : nullptr) {
    const double rows_per_second = song.getTempo() * 4.0 / 60.0;
    if (lfo->rate == dsp::LfoSettings::Rate::ROWS && rows_per_second > 0.0 && lfo->rows > 0.0f && rows_per_second / lfo->rows > dsp::kMaxLfoHertz)
      return fmt::format("Held to {} Hz at this tempo", static_cast<int>(dsp::kMaxLfoHertz));
  }
  return {};
}

} // namespace routingtext
