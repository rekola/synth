#include "TestFramework.h"

#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/playback/TrackFifo.h"

#include <cmath>

using namespace std;

namespace {

// A chunk whose sample at absolute position p is `p` itself, so a read can be checked by position.
AudioBuffer ramp(int64_t start, int frames, bool aux_a = false) {
  AudioBuffer chunk(1, aux_a, false, frames);
  for (int i = 0; i < frames; i++) chunk.getChannelData(0)[i] = static_cast<float>(start + i + 1);
  if (aux_a) {
    for (int i = 0; i < frames; i++) chunk.getChannel(Channel::AuxA)[i] = -static_cast<float>(start + i + 1);
  }
  return chunk;
}

const ChannelConfiguration kConfig(48000, 0);

} // namespace

TEST(track_fifo_reads_chunks_back_at_any_block_size) {
  TrackFifo fifo;
  for (int64_t start = 0; start < 2048; start += 512) CHECK(fifo.push(start, ramp(start, 512)));
  int64_t position = 0;
  bool all_exact = true, any_gap = false;
  for (int block : {128, 100, 77, 128, 256, 300}) {
    bool gap = false;
    auto out = fifo.read(position, block, kConfig, &gap);
    any_gap = any_gap || gap;
    for (int i = 0; i < block; i++) all_exact = all_exact && out.getChannelData(0)[i] == static_cast<float>(position + i + 1);
    position += block;
  }
  CHECK(all_exact);
  CHECK(!any_gap);
}

TEST(track_fifo_gives_silence_with_fades_for_a_missing_span_and_keeps_the_position) {
  TrackFifo fifo;
  CHECK(fifo.push(0, ramp(0, 256)));
  CHECK(fifo.push(512, ramp(512, 256))); // 256..511 never arrives in time

  bool gap = false;
  auto first = fifo.read(0, 384, kConfig, &gap);
  CHECK(gap);
  const float * a = first.getChannelData(0);
  CHECK(a[0] == 1.0f && a[191] == 192.0f); // data before the fade is untouched
  CHECK(a[255] < 256.0f && a[255] > 0.0f); // the last samples before the gap fade out
  CHECK(a[256] == 0.0f && a[383] == 0.0f); // the gap is silent

  auto second = fifo.read(384, 256, kConfig, &gap);
  const float * b = second.getChannelData(0);
  CHECK(b[127] == 0.0f); // 511 is still the gap
  CHECK(b[128] == 0.0f); // 512, the first sample of the chunk after it, fades in from zero
  CHECK(b[128 + 63] < 576.0f && b[128 + 63] > 0.0f);
  CHECK(b[128 + 64] == 577.0f); // and the fade ends after kFadeFrames, the position exactly where the chunk put it
  CHECK(b[255] == 640.0f);
}

TEST(track_fifo_places_a_late_chunk_at_its_own_position) {
  TrackFifo fifo;
  bool gap = false;
  auto silent = fifo.read(0, 128, kConfig, &gap); // nothing rendered yet
  CHECK(gap);
  CHECK(silent.numberOfFrames() == 128 && silent.numberOfChannels() == 0);
  CHECK(fifo.push(128, ramp(128, 256)));
  auto out = fifo.read(128, 128, kConfig, &gap);
  CHECK(out.getChannelData(0)[100] == 229.0f); // sample 228 has value 229: no drift from the late start
}

TEST(track_fifo_keeps_the_shape_the_track_made) {
  TrackFifo fifo;
  auto with_aux = ramp(0, 128, true);
  with_aux.setSolo(true);
  AudioBuffer silent_chunk(0, false, false, 128); // a silent span carries no channels
  CHECK(fifo.push(0, std::move(silent_chunk)));
  CHECK(fifo.push(128, std::move(with_aux)));

  auto out = fifo.read(64, 128, kConfig);
  CHECK(out.hasChannel(Channel::AuxA));
  CHECK(out.isSolo());
  CHECK(out.getChannelData(0)[0] == 0.0f);  // from the silent chunk
  CHECK(out.getChannelData(0)[64] == 1.0f); // the next chunk's first sample
  CHECK(out.getChannel(Channel::AuxA)[64] == -1.0f);
}

TEST(track_fifo_gives_slots_back_as_the_playhead_passes_them) {
  TrackFifo fifo(4);
  for (int i = 0; i < 4; i++) CHECK(fifo.push(i * 128, ramp(i * 128, 128)));
  CHECK(!fifo.push(512, ramp(512, 128))); // full
  fifo.read(0, 128, kConfig);
  CHECK(!fifo.push(512, ramp(512, 128))); // the first chunk is still being read at 0..127's end
  fifo.read(128, 128, kConfig);
  CHECK(fifo.push(512, ramp(512, 128)));
  CHECK(fifo.queued() == 4);
}

TEST(track_fifo_flush_starts_again_at_a_new_origin_without_a_fade_in) {
  TrackFifo fifo;
  CHECK(fifo.push(0, ramp(0, 256)));
  fifo.flush(10000);
  CHECK(fifo.queued() == 0);
  CHECK(fifo.pushedEnd() == 10000);
  CHECK(fifo.push(10000, ramp(10000, 256)));
  auto out = fifo.read(10000, 128, kConfig);
  CHECK(out.getChannelData(0)[0] == 10001.0f);
  CHECK(fifo.contiguousEnd(10000) == 10256);
}

TEST(track_fifo_cut_ignores_what_an_earlier_epoch_made_for_after_it_and_fades_the_next_in) {
  TrackFifo fifo;
  for (int64_t start = 0; start < 1024; start += 256) CHECK(fifo.push(start, ramp(start, 256), 0));
  fifo.cut(512, 1);
  bool gap = false;
  auto kept = fifo.read(256, 256, kConfig, &gap);
  CHECK(!gap);
  CHECK(kept.getChannelData(0)[0] == 257.0f);
  auto ignored = fifo.read(512, 128, kConfig, &gap);
  CHECK(gap);
  CHECK(ignored.numberOfChannels() == 0 || ignored.getChannelData(0)[100] == 0.0f);
  // The new epoch's chunk is heard, faded in, even over the span the old ones covered.
  CHECK(fifo.push(640, ramp(640, 256), 1));
  auto later = fifo.read(640, 256, kConfig, &gap);
  CHECK(later.getChannelData(0)[0] < 0.1f * 641.0f);
  CHECK(later.getChannelData(0)[255] == 896.0f);
  // An old-epoch chunk that arrives late for a span after the cut stays out.
  CHECK(fifo.push(1000, ramp(1000, 64), 0));
  auto stale = fifo.read(1000, 64, kConfig, &gap);
  CHECK(stale.numberOfChannels() == 0 || stale.getChannelData(0)[10] == 0.0f);
}

TEST(track_fifo_fades_out_and_in_around_a_late_chunk_that_lines_up_with_the_blocks) {
  TrackFifo fifo;
  fifo.setLookahead(512); // the producer is meant to be at least this far ahead
  CHECK(fifo.push(0, ramp(0, 128)));
  auto a = fifo.read(0, 128, kConfig); // nothing behind it: the producer is late
  CHECK(a.getChannelData(0)[127] < 128.0f && a.getChannelData(0)[127] > 0.0f);
  CHECK(a.getChannelData(0)[63] == 64.0f); // only the last kFadeFrames fade
  bool gap = false;
  fifo.read(128, 128, kConfig, &gap); // nothing at all
  CHECK(gap);
  CHECK(fifo.push(128, ramp(128, 128))); // the late chunk, contiguous with the earlier one: no gap flagged by the producer
  CHECK(fifo.push(256, ramp(256, 128)));
  CHECK(fifo.push(384, ramp(384, 1024)));
  auto c = fifo.read(256, 128, kConfig);
  CHECK(c.getChannelData(0)[0] == 0.0f); // fades in from silence
  CHECK(c.getChannelData(0)[10] < 267.0f);
  CHECK(c.getChannelData(0)[64] == 321.0f);
  CHECK(c.getChannelData(0)[127] == 384.0f); // and nothing fades out: the chunks behind it are ready
}

TEST(track_fifo_with_no_lookahead_does_not_judge_the_end_of_a_chunk) {
  TrackFifo fifo;
  CHECK(fifo.push(0, ramp(0, 128)));
  auto a = fifo.read(0, 128, kConfig);
  CHECK(a.getChannelData(0)[127] == 128.0f);
}
