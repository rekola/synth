#include "TestFramework.h"

#include "../src/audio/AudioBuffer.h"
#include "../src/playback/TrackFifo.h"
#include "../src/state/TrackState.h"

#include <utility>
#include <vector>

namespace {

class SumChildren : public TrackState {
 public:
  using TrackState::sumChildren;
};

constexpr auto future_flag = static_cast<AudioFlag>(1u << 31);

} // namespace

TEST(audio_metadata_survives_copy_move_and_sample_resets) {
  AudioBuffer original(2, false, true, 16, true);
  original.zero();
  original.addFlags(AudioFlag::OutOfRange);
  original.addFlags(future_flag);
  original.setBpm(120);
  original.getChannel(Channel::AuxB)[3] = 0.25f;

  const auto metadata = original.metadata();
  CHECK(metadata.has(AudioFlag::Solo));
  CHECK(metadata.has(AudioFlag::HasAuxB));
  CHECK(!metadata.has(AudioFlag::HasAuxA));
  CHECK(original.flags().has(AudioFlag::OutOfRange));
  CHECK(original.flags().has(future_flag));
  CHECK(!original.flags().structural().any());

  AudioBuffer copied(original);
  AudioBuffer moved(std::move(copied));
  AudioBuffer assigned;
  assigned = moved;
  AudioBuffer move_assigned;
  move_assigned = std::move(assigned);
  CHECK(move_assigned.metadata() == metadata);
  CHECK(move_assigned.hasShape(2, false, true));
  CHECK(move_assigned.numberOfChannels() == 3);
  CHECK(move_assigned.getBpm() == 120);
  CHECK(move_assigned.getChannel(Channel::AuxB)[3] == 0.25f);
  move_assigned.resize(32);
  CHECK(move_assigned.metadata() == metadata);
  CHECK(move_assigned.getChannel(Channel::AuxB)[3] == 0.25f);
  move_assigned.zero();
  CHECK(move_assigned.metadata() == metadata.structural());
  CHECK(move_assigned.getChannel(Channel::AuxB)[3] == 0.0f);
  move_assigned.addFlags(AudioFlag::OutOfRange);
  move_assigned.clear();
  CHECK(move_assigned.metadata() == metadata.structural());
  CHECK(move_assigned.numberOfFrames() == 0);
  move_assigned.setSolo(false);
  CHECK(!move_assigned.isSolo());
  CHECK(move_assigned.hasShape(2, false, true));
}

TEST(audio_metadata_mixing_diagnostics_cannot_change_buffer_layout_or_solo) {
  AudioBuffer src(1, true, false, 8, true);
  src.zero();
  src.getChannel(Channel::Main)[3] = 0.5f;
  src.getChannel(Channel::AuxA)[3] = 0.75f;
  src.addFlags(AudioFlag::OutOfRange);
  src.addFlags(future_flag);

  AudioBuffer dst(1, false, true, 8);
  dst.zero();
  dst.getChannel(Channel::AuxB)[3] = 0.25f;
  dst.mixNamed(src);
  CHECK(dst.hasShape(1, false, true));
  CHECK(dst.numberOfChannels() == 2);
  CHECK(!dst.isSolo());
  CHECK(dst.getChannel(Channel::Main)[3] == 0.5f);
  CHECK(dst.getChannel(Channel::AuxB)[3] == 0.25f);
  CHECK(dst.flags() == src.flags());

  dst.zero();
  dst.assignNamed(src, 0);
  CHECK(dst.hasShape(1, false, true));
  CHECK(!dst.isSolo());
  CHECK(dst.getChannel(Channel::Main)[3] == 0.5f);
  CHECK(dst.getChannel(Channel::AuxB)[3] == 0.0f);
  CHECK(dst.flags() == src.flags());

  dst.zero();
  dst.addFlags(src.metadata());
  CHECK(dst.hasShape(1, false, true));
  CHECK(!dst.isSolo());
  CHECK(dst.flags() == src.flags());

  AudioBuffer raw(1, true, false, 8);
  raw.zero();
  raw.mix(src);
  CHECK(raw.flags() == src.flags());
  CHECK(!raw.isSolo());
  raw.zero();
  raw.assign(src, 0);
  CHECK(raw.flags() == src.flags());
  raw.zero();
  raw.append(src);
  CHECK(raw.numberOfFrames() == 16);
  CHECK(raw.flags() == src.flags());
  CHECK(raw.getChannel(Channel::AuxA)[11] == 0.75f);

  AudioBuffer silent(0, false, false, 8, true);
  silent.addFlags(future_flag);
  raw.zero();
  raw.mixNamed(silent);
  CHECK(raw.flags().has(future_flag));
  CHECK(!raw.isSolo());
}

TEST(audio_metadata_solo_sum_excludes_unselected_shape_and_diagnostics) {
  ChannelConfiguration config;
  AudioBuffer excluded(1, true, false, 8);
  excluded.zero();
  excluded.getChannel(Channel::Main)[3] = 0.5f;
  excluded.addFlags(AudioFlag::OutOfRange);
  AudioBuffer solo(0, false, true, 8, true);
  solo.zero();
  solo.getChannel(Channel::AuxB)[3] = 0.25f;
  solo.addFlags(future_flag);
  AudioBuffer another_solo(solo);

  std::vector<AudioBuffer> rendered{excluded, solo, excluded, another_solo};
  auto out = SumChildren::sumChildren(rendered, 8, config);
  CHECK(out.isSolo());
  CHECK(out.hasShape(0, false, true));
  CHECK(!out.flags().has(AudioFlag::OutOfRange));
  CHECK(out.flags().has(future_flag));
  CHECK(out.getChannel(Channel::AuxB)[3] == 0.5f);

  // The same children in a different order must select the same shape.
  std::swap(rendered[0], rendered[1]);
  out = SumChildren::sumChildren(rendered, 8, config);
  CHECK(out.isSolo());
  CHECK(out.hasShape(0, false, true));
  CHECK(!out.flags().has(AudioFlag::OutOfRange));
  CHECK(out.getChannel(Channel::AuxB)[3] == 0.5f);

  // A silent solo track must still suppress the sounding siblings.
  rendered = {excluded, AudioBuffer(0, false, false, 8, true)};
  out = SumChildren::sumChildren(rendered, 8, config);
  CHECK(out.isSolo());
  CHECK(out.numberOfChannels() == 0);
  CHECK(!out.flags().any());

  solo.setSolo(false);
  rendered = {excluded, solo};
  out = SumChildren::sumChildren(rendered, 8, config);
  CHECK(!out.isSolo());
  CHECK(out.hasShape(1, true, true));
  CHECK(out.flags().has(AudioFlag::OutOfRange));
  CHECK(out.flags().has(future_flag));
  CHECK(out.getChannel(Channel::Main)[3] == 0.5f);
  CHECK(out.getChannel(Channel::AuxB)[3] == 0.25f);
}

TEST(audio_metadata_fifo_unions_only_overlapping_valid_chunks) {
  ChannelConfiguration config;
  TrackFifo fifo;
  AudioBuffer a(1, true, false, 16);
  a.zero();
  a.addFlags(AudioFlag::OutOfRange);
  a.getChannel(Channel::AuxA)[12] = 0.25f;
  AudioBuffer b(0, false, true, 16, true);
  b.zero();
  b.addFlags(future_flag);
  b.getChannel(Channel::AuxB)[3] = 0.5f;
  CHECK(fifo.push(0, a));
  CHECK(fifo.push(16, b));

  auto out = fifo.read(8, 16, config);
  CHECK(out.hasShape(1, true, true));
  CHECK(out.isSolo());
  CHECK(out.flags() == (a.flags() | b.flags()));
  CHECK(out.getChannel(Channel::AuxA)[4] == 0.25f);
  CHECK(out.getChannel(Channel::AuxB)[11] == 0.5f);

  auto empty = fifo.read(16, 0, config);
  CHECK(!empty.metadata().any());
  auto only_b = fifo.read(16, 16, config);
  CHECK(only_b.hasShape(0, false, true));
  CHECK(only_b.isSolo());
  CHECK(only_b.flags() == b.flags());

  // A seek invalidates a queued chunk including its metadata.
  CHECK(fifo.push(32, a));
  fifo.cut(32, 1);
  auto stale = fifo.read(32, 16, config);
  CHECK(stale.numberOfChannels() == 0);
  CHECK(!stale.metadata().any());

  // No channels need to be allocated to preserve a diagnostic and solo.
  AudioBuffer silent(0, false, false, 16, true);
  silent.addFlags(future_flag);
  CHECK(fifo.push(48, silent, 1));
  out = fifo.read(48, 16, config);
  CHECK(out.numberOfChannels() == 0);
  CHECK(out.isSolo());
  CHECK(out.flags().has(future_flag));
}
