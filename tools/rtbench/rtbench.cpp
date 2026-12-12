// Renders a song block by block the way the audio callback does, on a thread
// registered with the real-time heap, and reports what each block cost and
// what it asked of the heap. No audio device and no UI thread, so what it
// measures is the render path alone.
//
//   synth_rtbench [--frames N] [--blocks N] [--warmup N] [--sites] [--split] [--live N] song.xml
//
// --sites   print the places inside a callback that allocated, most often first
// --split   per top-level track, the time in its voices and in the effects
//           wrapped around it (a track's own chain), and the rest of its block
// --live N  play a note on the first instrument track every N blocks, and
//           report the blocks that carried one separately
#include "audio/AudioBuffer.h"
#include "ambisonic/MixerFactory.h"
#include "ambisonic/MixerType.h"
#include "instruments/InstrumentProvider.h"
#include "instruments/Oscillator.h"
#include "model/InstrumentTrack.h"
#include "model/Song.h"
#include "state/InstrumentTrackState.h"
#include "state/SongState.h"
#include "util/RtAudit.h"
#include "util/RenderProfile.h"
#include "util/RtHeap.h"
#include "util/ThreadSupport.h"

#include <fmt/format.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <execinfo.h>
#include <map>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

namespace {

// Allocation sites, recorded without allocating: a fixed table keyed by the
// frames of the stack.
constexpr int kDepth = 10;
struct Site {
  void * frames[kDepth];
  int depth = 0;
  uint64_t count = 0, bytes = 0;
};
constexpr size_t kSites = 4096;
Site g_sites[kSites];
size_t g_site_count = 0;
bool g_in_hook = false;

void recordSite(size_t bytes) {
  if (g_in_hook) return;
  g_in_hook = true;
  void * frames[kDepth + 3];
  int depth = backtrace(frames, kDepth + 3);
  // Skip the allocation machinery's own frames.
  int skip = std::min(depth, 3);
  uint64_t hash = 1469598103934665603ull;
  for (int i = skip; i < depth; i++) hash = (hash ^ reinterpret_cast<uintptr_t>(frames[i])) * 1099511628211ull;
  size_t slot = hash % kSites;
  for (size_t probe = 0; probe < kSites; probe++, slot = (slot + 1) % kSites) {
    auto & site = g_sites[slot];
    if (site.count == 0) {
      site.depth = depth - skip;
      std::memcpy(site.frames, frames + skip, static_cast<size_t>(site.depth) * sizeof(void *));
      g_site_count++;
    } else if (site.depth != depth - skip || std::memcmp(site.frames, frames + skip, static_cast<size_t>(site.depth) * sizeof(void *)) != 0) {
      continue;
    }
    site.count++;
    site.bytes += bytes;
    break;
  }
  g_in_hook = false;
}

std::string symbol(void * address) {
  char ** names = backtrace_symbols(&address, 1);
  std::string text = names ? names[0] : "?";
  std::free(names);
  auto open = text.find('(');
  auto plus = text.find('+', open);
  if (open != std::string::npos && plus != std::string::npos && plus > open + 1) {
    auto mangled = text.substr(open + 1, plus - open - 1);
    int status = 0;
    char * demangled = abi::__cxa_demangle(mangled.c_str(), nullptr, nullptr, &status);
    if (status == 0 && demangled) {
      text = demangled;
      std::free(demangled);
    } else {
      text = mangled;
    }
  }
  return text.size() > 150 ? text.substr(0, 150) : text;
}

double percentile(std::vector<double> & v, double p) {
  if (v.empty()) return 0;
  return v[std::min(v.size() - 1, static_cast<size_t>(p * static_cast<double>(v.size())))];
}

void report(const char * label, std::vector<double> & ms, double period_ms) {
  if (ms.empty()) return;
  std::sort(ms.begin(), ms.end());
  double sum = 0;
  for (double v : ms) sum += v;
  fmt::print("{:<12} n={} mean={:.4f} p50={:.4f} p99={:.4f} p99.9={:.4f} max={:.4f} ms  (period {:.3f} ms: mean {:.1f}%, p99 {:.1f}%, max {:.1f}%)\n", label, ms.size(),
             sum / static_cast<double>(ms.size()), percentile(ms, 0.5), percentile(ms, 0.99), percentile(ms, 0.999), ms.back(), period_ms,
             100.0 * sum / static_cast<double>(ms.size()) / period_ms, 100.0 * percentile(ms, 0.99) / period_ms, 100.0 * ms.back() / period_ms);
}

// Time added by the render path (render_profile), per top-level track, for the block in hand.
// A fixed table, so adding to it allocates nothing inside the measured callback.
struct SplitSink : render_profile::Sink {
  std::vector<int> ids;
  std::vector<int64_t> voices_ns, effects_ns;
  void prepare(std::vector<int> track_ids) {
    ids = std::move(track_ids);
    voices_ns.assign(ids.size(), 0);
    effects_ns.assign(ids.size(), 0);
  }
  void add(int track, bool effects, int64_t ns) override {
    for (size_t i = 0; i < ids.size(); i++) {
      if (ids[i] == track) {
        (effects ? effects_ns : voices_ns)[i] += ns;
        return;
      }
    }
  }
  void clearBlock() {
    std::fill(voices_ns.begin(), voices_ns.end(), 0);
    std::fill(effects_ns.begin(), effects_ns.end(), 0);
  }
};

} // namespace

int main(int argc, char * argv[]) {
  int frames = 128, blocks = 20000, warmup = 2000, live_every = 0;
  bool sites = false, split = false;
  std::string path;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--blocks") && i + 1 < argc) blocks = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--warmup") && i + 1 < argc) warmup = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--live") && i + 1 < argc) live_every = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--sites")) sites = true;
    else if (!std::strcmp(argv[i], "--split"))
      split = true;
    else path = argv[i];
  }
  if (path.empty()) {
    std::fprintf(stderr, "usage: synth_rtbench [--frames N] [--blocks N] [--warmup N] [--live N] [--sites] [--split] song.xml\n");
    return 1;
  }

  InstrumentProvider provider;
  provider.registerPath("kit.standard", std::make_shared<Oscillator>(WaveformType::SAW));
  Song song;
  if (!song.open(path, provider)) {
    std::fprintf(stderr, "can't open %s\n", path.c_str());
    return 1;
  }
  song.setContentPublished(true);
  int length = song.getArrangementLength();

  ChannelConfiguration config(48000, kAmbisonicOrder);
  double period_ms = 1000.0 * frames / 48000.0;

  std::vector<double> all_ms, live_ms;
  std::vector<std::vector<double>> phase_report;
  uint64_t allocations = 0, misses = 0, frees = 0;
  SplitSink split_sink;
  std::vector<std::vector<double>> track_voices_ms, track_effects_ms;
  std::vector<std::string> track_names;

  std::thread([&] {
    flushDenormalsToZero();
    rt_heap::enter();
    SongState state(config);
    state.initialize(song);
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    state.setIsPlaying(true);
    SongState::RenderPhaseTimes phases;
    state.setPhaseTimes(&phases);
    std::vector<double> tracks_ms, bus_ms, encode_ms;

    int track_id = -1;
    {
      auto content = song.readContent();
      if (split) {
        std::vector<int> ids;
        for (auto & track : content->tracks->master->getChildren()) {
          ids.push_back(track->getInternalId());
          track_names.push_back(fmt::format("track {} ({})", track->getInternalId(), track->getName()));
        }
        split_sink.prepare(std::move(ids));
        track_voices_ms.assign(split_sink.ids.size(), {});
        track_effects_ms.assign(split_sink.ids.size(), {});
        for (auto & v : track_voices_ms) v.reserve(static_cast<size_t>(blocks));
        for (auto & v : track_effects_ms) v.reserve(static_cast<size_t>(blocks));
        render_profile::sink = &split_sink;
      }
      for (auto & track : content->tracks->master->getChildren()) {
        if (track->getType() == TrackType::INSTRUMENT_CONTROL) {
          track_id = track->getInternalId();
          break;
        }
      }
    }

    all_ms.reserve(static_cast<size_t>(blocks));
    live_ms.reserve(static_cast<size_t>(blocks));
    int note_column = 0;
    for (int b = -warmup; b < blocks; b++) {
      if (b == 0) {
        rt_heap::resetStats();
        rt_audit::counters().allocations = 0;
        rt_audit::counters().frees = 0;
        rt_audit::counters().misses = 0;
        if (sites) rt_audit::setHook(recordSite);
      }
      if (state.getAbsolutePosition() >= length) state.setPosition(0);

      bool live = false;
      auto t0 = Clock::now();
      {
        rt_audit::Scope scope;
        mixer->reset();
        if (live_every > 0 && b >= 0 && b % live_every == 0 && track_id >= 0) {
          // What Player does for a PLAY_NOTE: the voice is built here, in the callback.
          auto content = song.readContent();
          auto * track_state = dynamic_cast<InstrumentTrackState *>(state.getChildByInternalId(track_id));
          auto track = content->tracks->master->getChildByInternalId(track_id);
          if (track_state && track) {
            if (auto instrument = track_state->getInstrumentSource(*content->tracks->pool)) {
              track_state->noteOn(note_column, *instrument, content->scalars.tuning, 0.8f, 60 + (b / live_every) % 24, NoteCoordinate(0, b, note_column));
              note_column = (note_column + 1) % 6;
              live = true;
            }
          }
        }
        phases = {};
        split_sink.clearBlock();
        state.renderBlock(frames, song, *mixer, false);
        auto encode_start = Clock::now();
        auto master = mixer->encode();
        (void)master;
        if (b >= 0) {
          tracks_ms.push_back(static_cast<double>(phases.tracks_ns) / 1e6);
          bus_ms.push_back(static_cast<double>(phases.bus_ns) / 1e6);
          encode_ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - encode_start).count());
        }
      }
      double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
      if (split && b >= 0) {
        for (size_t i = 0; i < split_sink.ids.size(); i++) {
          track_voices_ms[i].push_back(static_cast<double>(split_sink.voices_ns[i]) / 1e6);
          track_effects_ms[i].push_back(static_cast<double>(split_sink.effects_ns[i]) / 1e6);
        }
      }
      if (b >= 0) {
        all_ms.push_back(ms);
        if (live) live_ms.push_back(ms);
      }
    }
    render_profile::sink = nullptr;
    phase_report = {tracks_ms, bus_ms, encode_ms};
    rt_audit::setHook(nullptr);
    allocations = rt_audit::counters().allocations;
    frees = rt_audit::counters().frees;
    misses = rt_audit::counters().misses;
    rt_heap::leave();
  }).join();

  fmt::print("{}: {} frames ({:.3f} ms), {} blocks after {} warm-up\n", path, frames, period_ms, blocks, warmup);
  auto all_copy = all_ms;
  report("all blocks", all_copy, period_ms);
  report("live-note", live_ms, period_ms);
  if (phase_report.size() == 3) {
    report("  tracks (render and sum)", phase_report[0], period_ms);
    report("  send bus", phase_report[1], period_ms);
    report("  decode (encode())", phase_report[2], period_ms);
  }
  if (split) {
    // Mean per block (every block, so a track that is silent for part of the song counts as 0 then).
    fmt::print("\nper track, mean ms per block (period {:.3f} ms); voices include the track's own mix, effects are the wrapper tracks' processing:\n", period_ms);
    fmt::print("{:<34} {:>10} {:>10} {:>10} {:>10} {:>9}\n", "track", "voices", "effects", "voices p99", "effects p99", "effects %");
    double total_voices = 0, total_effects = 0;
    for (size_t i = 0; i < track_names.size(); i++) {
      auto mean = [](const std::vector<double> & v) {
        double sum = 0;
        for (double x : v) sum += x;
        return v.empty() ? 0.0 : sum / static_cast<double>(v.size());
      };
      double voices = mean(track_voices_ms[i]), effects = mean(track_effects_ms[i]);
      total_voices += voices;
      total_effects += effects;
      auto sorted_voices = track_voices_ms[i], sorted_effects = track_effects_ms[i];
      std::sort(sorted_voices.begin(), sorted_voices.end());
      std::sort(sorted_effects.begin(), sorted_effects.end());
      fmt::print("{:<34} {:>10.4f} {:>10.4f} {:>10.4f} {:>10.4f} {:>8.1f}%\n", track_names[i], voices, effects, percentile(sorted_voices, 0.99), percentile(sorted_effects, 0.99),
                 voices + effects > 0 ? 100.0 * effects / (voices + effects) : 0.0);
    }
    double tracks_mean = 0;
    for (double x : phase_report[0]) tracks_mean += x;
    tracks_mean = phase_report[0].empty() ? 0 : tracks_mean / static_cast<double>(phase_report[0].size());
    fmt::print("{:<34} {:>10.4f} {:>10.4f}   (of {:.4f} ms in all tracks: the rest, {:.4f} ms, is note events, voice construction and the sum)\n", "all", total_voices, total_effects, tracks_mean,
               tracks_mean - total_voices - total_effects);
  }
  fmt::print("operator new calls in callbacks: {} ({:.1f} per block), frees {}, served by malloc instead of the pool: {}, foreign frees: {}\n", allocations,
             static_cast<double>(allocations) / blocks, frees, misses, rt_heap::stats().foreign_frees);

  if (sites) {
    std::vector<const Site *> ordered;
    for (auto & s : g_sites)
      if (s.count) ordered.push_back(&s);
    std::sort(ordered.begin(), ordered.end(), [](const Site * a, const Site * b) { return a->count > b->count; });
    std::printf("\nallocation sites (%zu distinct), most frequent first:\n", ordered.size());
    for (size_t i = 0; i < ordered.size() && i < 25; i++) {
      std::printf("%8llu calls %10llu bytes\n", static_cast<unsigned long long>(ordered[i]->count), static_cast<unsigned long long>(ordered[i]->bytes));
      for (int f = 0; f < std::min(ordered[i]->depth, 6); f++) std::printf("      %s\n", symbol(ordered[i]->frames[f]).c_str());
    }
  }
  return 0;
}
