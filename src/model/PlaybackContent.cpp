#include "PlaybackContent.h"

#include <algorithm>
#include <functional>

namespace {

uint64_t mix(uint64_t h) {
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdULL;
  h ^= h >> 33;
  h *= 0xc4ceb9fe1a85ec53ULL;
  h ^= h >> 33;
  return h;
}

uint64_t combine(uint64_t seed, uint64_t value) { return mix(seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2))); }

uint64_t hashString(const std::string & s) { return std::hash<std::string>()(s); }

uint64_t digestSample(const SampleContent & content) {
  uint64_t h = content.identity();
  h = combine(h, static_cast<uint64_t>(content.getBuffer() ? content.getBuffer()->numberOfFrames() : -1));
  h = combine(h, std::hash<float>()(content.getInPoint()));
  h = combine(h, std::hash<float>()(content.getOutPoint()));
  h = combine(h, static_cast<uint64_t>(content.getOriginalTempo()));
  h = combine(h, std::hash<float>()(content.getOriginalStandardPitch()));
  return combine(h, static_cast<uint64_t>(content.getNativeSampleRate()));
}

uint64_t digestPattern(const Pattern & pattern) {
  uint64_t h = static_cast<uint64_t>(pattern.getLength());
  uint64_t rows = 0;
  for (auto & [ row, notes ] : pattern.getNotesByRow()) {
    uint64_t r = combine(1, row);
    for (auto & n : notes) {
      r = combine(r, static_cast<uint64_t>(n.isDefined()));
      r = combine(r, static_cast<uint64_t>(n.toCode() + 1000));
      r = combine(r, static_cast<uint64_t>(n.getVelocity()));
      r = combine(r, static_cast<uint64_t>(n.getDelay()));
      for (char c : n.getFx()) r = combine(r, static_cast<uint64_t>(c));
      r = combine(r, static_cast<uint64_t>(n.getPitchGlideCode() + 1));
    }
    rows += r;
  }
  for (auto & [ row, commands ] : pattern.getCommandsByRow()) {
    uint64_t r = combine(2, row);
    for (auto & c : commands) r = combine(r, hashString(to_string(c)));
    rows += r;
  }
  return combine(h, rows);
}

uint64_t digestClip(const Clip & clip) {
  uint64_t h = hashString(clip.getId());
  h = combine(h, static_cast<uint64_t>(clip.getLeafTrackId()));
  h = combine(h, static_cast<uint64_t>(clip.getLength()));
  h = combine(h, static_cast<uint64_t>(clip.isLooping()));
  h = combine(h, static_cast<uint64_t>(clip.hasStopButton()));
  h = combine(h, digestPattern(clip.getLeafPattern()));
  for (auto & layer : clip.getSampleLayers()) h = combine(h, digestSample(layer));
  return h;
}

}  // namespace

uint64_t
contentDigest(const SongScalars & scalars, const Arrangement & arrangement, const std::unordered_map<int, std::vector<Clip> > & clips_by_track, const std::vector<SceneContent> & scenes) {
  uint64_t total = 0;
  uint64_t s = combine(20, static_cast<uint64_t>(scalars.tempo));
  s = combine(s, static_cast<uint64_t>(scalars.swing));
  s = combine(s, std::hash<float>()(scalars.standard_pitch));
  s = combine(s, static_cast<uint64_t>(scalars.time_signature.numerator * 100 + scalars.time_signature.denominator));
  s = combine(s, static_cast<uint64_t>(scalars.running_bars.signature.numerator * 100 + scalars.running_bars.signature.denominator));
  s = combine(s, static_cast<uint64_t>(scalars.running_bars.origin));
  s = combine(s, static_cast<uint64_t>(scalars.launch_quantization));
  s = combine(s, static_cast<uint64_t>(scalars.limiter));
  s = combine(s, static_cast<uint64_t>(scalars.tuning));
  s = combine(s, std::hash<float>()(scalars.ear_height));
  s = combine(s, static_cast<uint64_t>(scalars.floor_reflection_enabled));
  s = combine(s, std::hash<float>()(scalars.floor_reflection_strength));
  s = combine(s, std::hash<float>()(scalars.ground_absorption));
  s = combine(s, static_cast<uint64_t>(scalars.scale_corrections.edo * 100 + scalars.scale_corrections.key));
  for (int step = 0; step < scalars.scale_corrections.edo; step++) {
    auto index = static_cast<size_t>(step);
    if (scalars.scale_corrections.present[index]) s = combine(s, static_cast<uint64_t>(step * 100000 + std::llround(scalars.scale_corrections.cents[index] * Note::kFineUnitsPerCent) + 50000));
  }
  total += s;
  for (size_t i = 0; i < scenes.size(); i++) {
    auto & scene = scenes[i];
    total += combine(combine(combine(combine(16, i), static_cast<uint64_t>(scene.tempo)), static_cast<uint64_t>(scene.time_signature.numerator * 100 + scene.time_signature.denominator)),
                     static_cast<uint64_t>(scene.follow_action));
  }
  for (auto & [ track_id, pattern ] : arrangement.getPatternsByTrack()) total += combine(combine(10, static_cast<uint64_t>(track_id)), digestPattern(pattern));
  for (auto & [ track_id, instances ] : arrangement.getInstancesByTrack()) {
    uint64_t t = combine(11, static_cast<uint64_t>(track_id));
    for (auto & [ row, clip_id ] : instances) t = combine(combine(t, row), hashString(clip_id));
    total += t;
  }
  for (auto & [row, bpm] : arrangement.getTempoChanges()) total += combine(combine(14, static_cast<uint64_t>(row)), static_cast<uint64_t>(bpm));
  for (auto & [row, signature] : arrangement.getSignatureChanges()) total += combine(combine(15, static_cast<uint64_t>(row)), static_cast<uint64_t>(signature.numerator * 100 + signature.denominator));
  for (auto & [ track_id, content ] : arrangement.getSampleBackgroundsByTrack()) total += combine(combine(12, static_cast<uint64_t>(track_id)), digestSample(content));
  for (auto & [ track_id, clips ] : clips_by_track) {
    uint64_t t = combine(13, static_cast<uint64_t>(track_id));
    for (auto & clip : clips) t = combine(t, digestClip(clip));
    total += t;
  }
  return total;
}

void
ContentPublisher::publish(std::unique_ptr<PlaybackContent> content) {
  auto generation = published_generation_.load() + 1;
  content->generation = generation;
  auto * raw = content.get();
  owned_.push_back(std::move(content));
  current_.store(raw);
  published_generation_.store(generation);

  // Anything older than what the reader announced (or, with the reader
  // idle, anything but the newest) can no longer be reached.
  auto keep_from = generation;
  for (auto & slot : reader_generation_) keep_from = std::min(keep_from, slot.load());
  for (auto it = owned_.begin(); it != owned_.end();) {
    if ((*it)->generation < keep_from) it = owned_.erase(it);
    else ++it;
  }
}
