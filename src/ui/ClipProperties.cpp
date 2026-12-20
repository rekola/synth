#include "InteractiveUI.h"

#include "../Controller.h"
#include "../model/ArrangementOps.h"
#include "../model/PatternBlockOps.h"
#include "ClipGrid.h"
#include "PatternEditor.h"

#include <cellui/FormModal.h>

#include <algorithm>
#include <charconv>
#include <limits>
#include <random>
#include <fmt/format.h>

namespace {

ClipView clipAt(const Song & song, int track, int slot) {
  if (slot < 0) return {};
  return song.getClips(track)[static_cast<size_t>(slot)];
}

std::optional<int> rowCount(const std::string & text, int minimum, int maximum) {
  int value = 0;
  auto end = text.data() + text.size();
  auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc{} || result.ptr != end || value < minimum || value > maximum) return std::nullopt;
  return value;
}

cellui::FormField integerField(std::string label, int value, int minimum, int maximum, std::string hint = {}) {
  cellui::FormField field{std::move(label), cellui::FieldKind::NUMBER, std::to_string(value), std::move(hint)};
  field.required = true;
  field.check = [minimum, maximum](const std::string & text) {
    return rowCount(text, minimum, maximum) ? std::string() : fmt::format("Enter a whole number from {} to {}", minimum, maximum);
  };
  return field;
}

std::string musicalLength(int rows, int bar, int beat) {
  std::string text;
  auto append = [&text](int count, const char * unit) {
    if (count > 0) text += fmt::format("{}{} {}{}", text.empty() ? "" : " ", count, unit, count == 1 ? "" : "s");
  };
  append(rows / bar, "bar");
  append(rows % bar / beat, "beat");
  append(rows % bar % beat, "row");
  return text;
}

double sampleSeconds(SampleLayerView layer) {
  auto buffer = layer.getBuffer();
  auto rate = layer.getNativeSampleRate();
  return buffer && rate > 0 ? static_cast<double>(buffer->numberOfFrames()) / rate : 0.0;
}

} // namespace

std::optional<InteractiveUI::ClipTarget>
InteractiveUI::selectedClip() const {
  if (getView() != View::LIVE || messagesShown()) return std::nullopt;
  const auto & song = getController().getSong();
  const auto active = active_element_.lock();
  if (active == clip_grid_) {
    auto tracks = song.getPlayableTrackIds();
    int column = clip_grid_->getCursorTrackIndex();
    int slot = clip_grid_->getCursorClipIndex();
    if (column >= 0 && column < static_cast<int>(tracks.size()) && slot >= 0)
      return ClipTarget{tracks[static_cast<size_t>(column)], slot};
  }
  if (active == pattern_editor_) {
    int track_id = song.getCurrentTrackId();
    if (auto scene = pattern_editor_->selectedLiveScene(track_id)) return ClipTarget{track_id, *scene};
  }
  return std::nullopt;
}

void InteractiveUI::showClipProperties(bool focus_length) {
  auto target = selectedClip();
  auto song = getController().getCurrentSong();
  if (!target || !song) return setStatus("Select a clip in Live View");
  const auto [track_id, slot] = *target;
  auto clip = clipAt(*song, track_id, slot);
  if (!clip || clip.isEmpty()) return setStatus("Select a populated clip");
  auto clip_id = std::string(clip.getId());
  auto clip_node = clip.node();
  const int length = std::max(1, clip.getLength());
  auto pattern = clip.getLeafPattern();
  const bool sample = clip.hasSample();
  const auto layer_count = clip.sampleLayerCount();
  const bool single_layer = sample && layer_count == 1;
  const auto layer_node = single_layer ? clip.sampleLayer(0).node() : doc::kNoNode;
  const int pattern_length = pattern.getLength();
  const int bar = std::max(1, song->getSceneBarRows(slot));
  const int beat = std::max(1, song->getSceneBeatRows(slot));
  constexpr size_t name_field = 0, length_field = 1, loop_field = 2, repeat_field = 3;
  constexpr size_t trim_start = 3, trim_end = 4, tempo_field = 5, pitch_field = 6;
  std::vector<cellui::FormField> fields{
      {"Name", cellui::FieldKind::TEXT, clip.getName(), "Unnamed clip"},
      integerField("Length (rows)", length, 1, Song::kMaxArrangementRows),
      {"Loop playback", cellui::FieldKind::CHECKBOX, clip.isLooping() ? "1" : "0"}};
  if (!sample) {
    fields.push_back(integerField("Pattern repeat (0 = clip)", pattern_length, 0, Song::kMaxArrangementRows,
                                  "0 follows the clip length"));
  } else if (single_layer) {
    auto layer = clip.sampleLayer(0);
    fields.push_back({"Trim start (s)", cellui::FieldKind::NUMBER, fmt::format("{}", layer.getInPoint()), {}, true});
    fields.push_back({"Trim end (s)", cellui::FieldKind::NUMBER, fmt::format("{}", layer.getOutPoint()), {}, true});
    fields.push_back(integerField("Source tempo (BPM)", layer.getOriginalTempo(), 0, std::numeric_limits<short>::max(), "0 is unknown"));
    fields.push_back({"Source A4 (Hz)", cellui::FieldKind::NUMBER, fmt::format("{}", layer.getOriginalStandardPitch()), {}, true});
  }
  std::vector<std::pair<std::string, ClipAction>> actions{
      {"None", ClipAction::NONE}, {"Double length", ClipAction::DOUBLE}, {"Halve length", ClipAction::HALVE}};
  if (sample) {
    actions.emplace_back("View sample details…", ClipAction::SAMPLE_DETAILS);
  } else {
    actions.emplace_back("Fit length to stored rows", ClipAction::FIT);
    if (!pattern.getNotesByRow().empty()) actions.emplace_back("Quantize clip", ClipAction::QUANTIZE);
    if (pattern.hasSoundingNote()) actions.emplace_back("Humanize clip", ClipAction::HUMANIZE);
  }
  actions.emplace_back("Duplicate to next empty slot", ClipAction::DUPLICATE);
  actions.emplace_back("Launch clip", ClipAction::LAUNCH);
  actions.emplace_back("Stop track clips", ClipAction::STOP);
  actions.emplace_back("Copy clip", ClipAction::COPY);
  actions.emplace_back("Cut clip", ClipAction::CUT);
  actions.emplace_back("Replace from clipboard", ClipAction::PASTE);
  actions.emplace_back("Delete clip", ClipAction::DELETE_CLIP);
  if (resolveInstanceAt(*song, track_id, getController().getPlaybackInfo().getAbsolutePosition()).clip_index == slot)
    actions.emplace_back("Merge instance into background", ClipAction::MERGE);

  const size_t action_field = fields.size();
  fields.push_back({"Action on OK", cellui::FieldKind::CHOICE, actions.front().first});
  for (const auto & [label, action] : actions) fields.back().options.push_back(label);

  const auto * track = song->getMasterTrack().getChildByInternalId(track_id);
  const auto title = fmt::format("Clip properties · {} · Scene {}",
                                 track && !track->getDisplayName().empty() ? track->getDisplayName() : "Track", slot + 1);
  const double seconds = single_layer ? sampleSeconds(clip.sampleLayer(0)) : 0.0;
  std::vector<std::string> values;
  std::vector<std::string> initial;
  {
    redraw_requested_ = true;
    backend_.requestFrame();
    cellui::FormModal form(*this, getPlane(), eventLoop(), title, std::move(fields));
    initial = form.texts();
    if (focus_length) form.setFocus(length_field);
    form.setSummary([=](const std::vector<std::string> & now) {
      auto rows = rowCount(now[length_field], 1, Song::kMaxArrangementRows);
      auto duration = rows ? musicalLength(*rows, bar, beat) : std::string();
      if (sample) duration += fmt::format("{}{} sample layer{}", duration.empty() ? "" : " · ",
                                          layer_count, single_layer ? "" : "s");
      return duration;
    });
    if (single_layer) {
      form.setCheck([=](const std::vector<std::string> & now) {
        auto start = cellui::parseFormNumber(now[trim_start]);
        auto end = cellui::parseFormNumber(now[trim_end]);
        auto pitch = cellui::parseFormNumber(now[pitch_field]);
        if ((now[trim_start] != initial[trim_start] || now[trim_end] != initial[trim_end]) &&
            (!start || !end || *start < 0 || *end < 0 || *start + *end >= seconds))
          return std::string("Trims must leave some audio in the sample.");
        if (!pitch || *pitch <= 0 || *pitch > std::numeric_limits<float>::max() || static_cast<float>(*pitch) == 0.0f)
          return std::string("Enter a positive source pitch.");
        return std::string();
      });
    }
    if (form.showModal() == 0) values = form.texts();
  }
  force_next_render_ = true;
  if (values.empty()) return;
  auto current = clipAt(*song, track_id, slot);
  if (song != getController().getCurrentSong() || !current || current.isEmpty() ||
      current.node() != clip_node || current.getId() != clip_id)
    return setStatus("The selected clip has changed");
  auto new_length = rowCount(values[length_field], 1, Song::kMaxArrangementRows).value_or(length);
  auto new_repeat = sample ? 0 : rowCount(values[repeat_field], 0, Song::kMaxArrangementRows).value_or(pattern_length);
  bool new_loop = values[loop_field] == "1";
  bool rename = values[name_field] != initial[name_field];
  bool resize = values[length_field] != initial[length_field] && new_length != current.getLength();
  bool update_loop = values[loop_field] != initial[loop_field] && new_loop != current.isLooping();
  bool update_repeat = !sample && values[repeat_field] != initial[repeat_field] &&
                       new_repeat != current.getLeafPattern().getLength();
  bool update_sample = single_layer && !std::equal(values.begin() + trim_start, values.begin() + pitch_field + 1,
                                                   initial.begin() + trim_start);
  if (update_sample && (current.sampleLayerCount() != 1 || current.sampleLayer(0).node() != layer_node))
    return setStatus("The selected sample layer has changed");
  bool change_playback = resize || update_loop || update_repeat || update_sample;
  if (change_playback && getController().getClipPlayer().clipInUse(track_id, slot))
    return setStatus("Stop the clip before changing its playback properties");
  if (change_playback || rename) {
    Song::Edit edit(*song, "edit clip properties");
    if (rename) current.setName(values[name_field]);
    if (resize) current.setLength(new_length);
    if (update_loop) current.setLooping(new_loop);
    if (update_repeat) current.getLeafPattern().setLength(new_repeat);
    if (update_sample) {
      auto layer = current.sampleLayer(0);
      if (values[trim_start] != initial[trim_start])
        layer.setInPoint(static_cast<float>(*cellui::parseFormNumber(values[trim_start])));
      if (values[trim_end] != initial[trim_end])
        layer.setOutPoint(static_cast<float>(*cellui::parseFormNumber(values[trim_end])));
      if (values[tempo_field] != initial[tempo_field])
        layer.setOriginalTempo(static_cast<short>(*rowCount(values[tempo_field], 0, std::numeric_limits<short>::max())));
      if (values[pitch_field] != initial[pitch_field])
        layer.setOriginalStandardPitch(static_cast<float>(*cellui::parseFormNumber(values[pitch_field])));
    }
  }
  if (resize) pattern_editor_->clipLengthChanged(track_id, slot, new_length);
  auto choice = std::find_if(actions.begin(), actions.end(), [&](const auto & e) { return e.first == values[action_field]; });
  if (choice != actions.end()) runClipAction(*target, choice->second);
}

void InteractiveUI::scaleClipLength(bool double_length) {
  if (auto target = selectedClip()) return runClipAction(*target, double_length ? ClipAction::DOUBLE : ClipAction::HALVE);
  setStatus("Select a clip in Live View");
}

void InteractiveUI::setClipLength(ClipTarget target, int length) {
  auto & song = getController().getSong();
  auto clip = clipAt(song, target.track_id, target.slot);
  if (!clip || clip.isEmpty()) return setStatus("Select a populated clip");
  if (length == std::max(1, clip.getLength())) return;
  {
    Song::Edit edit(song, "change clip length");
    clip.setLength(length);
  }
  pattern_editor_->clipLengthChanged(target.track_id, target.slot, length);
  setStatus(fmt::format("Clip length: {} rows", length));
}

void InteractiveUI::runClipAction(ClipTarget target, ClipAction action) {
  if (action == ClipAction::NONE) return;
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & player = controller.getClipPlayer();
  const auto [track_id, slot] = target;
  auto clip = clipAt(song, track_id, slot);
  if (!clip || clip.isEmpty()) return setStatus("Select a populated clip");

  if (action == ClipAction::LAUNCH) return player.triggerClip(track_id, slot);
  if (action == ClipAction::STOP) return player.stopTrack(track_id);
  if (action == ClipAction::SAMPLE_DETAILS) {
    std::string details;
    auto layers = clip.getSampleLayers();
    for (size_t i = 0; i < layers.size(); ++i) {
      auto layer = layers[i];
      auto bpm = layer.getOriginalTempo();
      details += fmt::format(
          "## Layer {}\n\n{:.3f} s · {} Hz · source tempo {} · A4 {} Hz\n\n"
          "Trim start {} s · Trim end {} s\n\n",
          i + 1, sampleSeconds(layer), layer.getNativeSampleRate(),
          bpm > 0 ? std::to_string(bpm) + " BPM" : "unknown",
          layer.getOriginalStandardPitch(), layer.getInPoint(), layer.getOutPoint());
    }
    return showInfoDialog("Clip sample details", details);
  }
  if (action == ClipAction::DUPLICATE) {
    auto clips = song.getClips(track_id);
    auto destination = static_cast<size_t>(slot + 1);
    while (destination < clips.size() && !clips[destination].isEmpty()) ++destination;
    auto placed = placeClipCopy(song, track_id, static_cast<int>(destination), clip.toClip());
    if (placed >= 0) setStatus(fmt::format("Clip copied to scene {}", placed + 1));
    return;
  }
  if (action != ClipAction::COPY && player.clipInUse(track_id, slot))
    return setStatus("Stop the clip before editing it");

  const int length = std::max(1, clip.getLength());
  auto pattern = clip.getLeafPattern();
  switch (action) {
    case ClipAction::DOUBLE:
      if (length > Song::kMaxArrangementRows / 2) return setStatus("Doubling would exceed the maximum clip length");
      return setClipLength(target, 2 * length);
    case ClipAction::HALVE:
      return setClipLength(target, std::max(1, length / 2));
    case ClipAction::FIT:
      return setClipLength(target, std::clamp(pattern.getContentEnd(), 1, Song::kMaxArrangementRows));
    case ClipAction::QUANTIZE:
      return setStatus(quantizeClip(song, track_id, slot) ? "Quantised clip" : "No notes to quantise");
    case ClipAction::HUMANIZE: {
      if (clip.hasSample() || !pattern.hasSoundingNote()) return setStatus("No notes to humanize");
      static NoiseGenerator rng{std::random_device{}()};
      {
        Song::Edit edit(song, "humanize clip");
        humanizePattern(pattern, HumanizeAmount(), rng);
      }
      return setStatus("Humanized clip");
    }
    case ClipAction::DELETE_CLIP:
      player.deleteClip(track_id, slot);
      return;
    case ClipAction::COPY:
    case ClipAction::CUT:
    case ClipAction::PASTE: {
      auto tracks = song.getPlayableTrackIds();
      auto column = std::find(tracks.begin(), tracks.end(), track_id);
      if (column == tracks.end()) return;
      clip_grid_->setCursorTrackIndex(static_cast<int>(column - tracks.begin()));
      clip_grid_->setCursorClipIndex(slot);
      clip_grid_->executeCommand(action == ClipAction::COPY ? "kill-ring-save" : action == ClipAction::CUT ? "kill-region"
                                                                                                           : "yank");
      return;
    }
    case ClipAction::MERGE: {
      int row = controller.getPlaybackInfo().getAbsolutePosition();
      if (resolveInstanceAt(song, track_id, row).clip_index != slot)
        return setStatus("Move the transport to this clip's arrangement instance first");
      song.setCurrentTrackId(track_id);
      controller.sendCommand("merge-clip-to-background");
      return;
    }
    case ClipAction::NONE:
    case ClipAction::DUPLICATE:
    case ClipAction::LAUNCH:
    case ClipAction::STOP:
    case ClipAction::SAMPLE_DETAILS:
      return;
  }
}
