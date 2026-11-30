#include "OfflineRenderer.h"

#include "../model/Song.h"
#include "../state/SongState.h"
#include "../ambisonic/MixerFactory.h"

#include <cmath>

OfflineRenderResult
renderSongOffline(const Song & song, const ChannelConfiguration & channel_config, MixerType mixer_type,
		  int block_frames, int max_tail_seconds, float silence_threshold, bool use_legacy_binaural,
		  std::shared_ptr<const SofaHrtf> hrtf) {
  OfflineRenderResult result;
  result.channels = channel_config.getDeviceChannels();
  result.sampleRate = channel_config.getAudioOutSampleRate();

  int total_rows = song.getArrangementLength();
  if (!total_rows) return result;

  SongState state(channel_config);
  state.initialize(song);
  state.setIsPlaying(true);

  auto mixer = createMixer(channel_config, mixer_type, use_legacy_binaural, hrtf);

  int tail_frames = 0;
  int last_position = 0;

  // One copy of the arrangement and clips for the whole render, not one per
  // block - nothing edits the song meanwhile.
  bool was_published = song.isContentPublished();
  if (!was_published) song.pinContent();

  while (true) {
    // The song ends past its last row, or where a jump back (a pattern
    // break to an earlier locator) would loop it - one pass renders.
    auto position = state.getAbsolutePosition();
    if (state.isPlaying() && (position >= total_rows || position < last_position)) {
      state.setIsPlaying(false); // keep rendering the tail
    }
    last_position = position;

    state.renderBlock(block_frames, song, *mixer);
    auto master = mixer->encode();

    auto base = result.interleaved.size();
    result.interleaved.resize(base + static_cast<size_t>(block_frames) * static_cast<size_t>(result.channels));

    float peak = 0.0f;
    for (int c = 0; c < result.channels; c++) {
      auto channel_data = master.getChannelData(c);
      for (int i = 0; i < block_frames; i++) {
	auto v = channel_data[i];
	result.interleaved[base + static_cast<size_t>(i) * static_cast<size_t>(result.channels) + static_cast<size_t>(c)] = v;
	auto a = fabsf(v);
	if (a > peak) peak = a;
      }
    }

    if (!state.isPlaying()) {
      tail_frames += block_frames;
      if (peak < silence_threshold || tail_frames >= max_tail_seconds * result.sampleRate) break;
    }
  }

  if (!was_published) song.unpinContent();
  return result;
}
