#include "VisualizationThread.h"
#include "../Controller.h"
#include "AudioBlockEvent.h"
#include "../ambisonic/Mixer.h"
#include "../ambisonic/MixerFactory.h"

#include <algorithm>
#include <array>
#include <memory>

using namespace std;

VisualizationThread::VisualizationThread(Controller * controller) : controller_(controller) { }
VisualizationThread::~VisualizationThread() { }

void
VisualizationThread::handleAudioBlockEvent(AudioBlockEvent & ev) {
  if (ev.getMaster().empty()) {
    terminate_ = true;
    return;
  }

  // The meter is fed for every block (unlike the FFT/DirAC payloads below, each gated
  // behind its own throttle), the cadence a level meter needs to read as live
  // (see Player.cpp for why this scan runs here rather than on the real-time audio thread).
  // Raw, pre-mixdown per-channel loudness for the UI's volume meter - the
  // ambisonic bus (whatever regular channel count is active), then
  // always AuxA/AuxB last (see SongState::renderBlock()'s aux_a_sum_/
  // aux_b_sum_, and AudioBlockEvent.h for why they arrive as separate
  // fields from raw_bus).
  // An empty raw bus means the mixer accumulated nothing: silent by
  // structure, so the meter reads zero without scanning anything.
  const bool silent = !ev.getRawBus().hasChannel(Channel::Main);
  auto channel_loudness = silent
                              ? std::vector<float>(static_cast<size_t>(controller_->getChannelConfiguration().numberOfChannels()), 0.0f)
                              : ev.getRawBus().calculateLoudness();

  // Meter legend - each *character* lines up with one meter *column* (2
  // samples per meter column), so the label reads as an actual legend for
  // the bars beneath it rather than just a compact tag: the "A" for
  // AuxA/AuxB is always placed at the exact column index where the aux
  // channels themselves start (padded with spaces to get there), never
  // just appended to the end of the text. There is no plain-stereo
  // config any more (ChannelConfiguration::STEREO was removed - every
  // config is MONO or AMBISONIC), so there's no "2 regular channels"
  // case to label here.
  //
  // "M" always marks where the Main (regular/ambisonic) channels start,
  // "A" where AuxA/AuxB start - never "A" for both meanings in the same
  // label. mono+aux (1 regular -> padded to 2 -> 1 col, then aux -> col
  // 1): "M" (mono) + "A" (aux, col 1) = "MA". Order-1 ambisonic (4
  // regular -> 2 cols, then aux -> col 2): "M4" (Main, 4 channels) + "A"
  // (col 2) = "M4A". Order-2 (9 regular, odd -> padded to 10 -> 5 cols,
  // then aux -> col 5): "M1-9" + " " (col 4) + "A" (col 5) = "M1-9 A".
  // Order-3 (16 regular, even -> 8 cols, then aux -> col 8): "M1-16" + 3
  // spaces (cols 5-7) + "A" (col 8) = "M1-16   A".
  std::string meter_label;
  switch (channel_loudness.size()) {
  case 1: meter_label = "MA"; break;
  case 4: meter_label = "M4A"; break;
  case 9: meter_label = "M1-9 A"; break;
  case 16: meter_label = "M1-16   A"; break;
  default: break;
  }

  // Pad to an even count before appending AuxA/AuxB - the channel meter
  // packs 2 samples per character cell, so the aux channels only land
  // together in the *same* cell (rather than the last regular channel
  // pairing with AuxA, leaving AuxB alone) when they start at an even
  // index. Order-2 ambisonic (9, odd) needs this; stereo (2) and order-1
  // ambisonic (4) are already even.
  if (channel_loudness.size() % 2 == 1) channel_loudness.push_back(0.0f);

  // One column each, an absent aux channel (nothing sent) reading zero.
  auto aux_a = ev.getAuxA().hasChannel(Channel::Main) ? ev.getAuxA().calculateLoudness() : std::vector<float>{0.0f};
  auto aux_b = ev.getAuxB().hasChannel(Channel::Main) ? ev.getAuxB().calculateLoudness() : std::vector<float>{0.0f};
  channel_loudness.insert(channel_loudness.end(), aux_a.begin(), aux_a.end());
  channel_loudness.insert(channel_loudness.end(), aux_b.begin(), aux_b.end());
  // Meter ballistics use the duration represented by this audio block, not wall-clock
  // time between visualization callbacks. The queue may be delayed or drained in bursts.
  const float block_duration_seconds = sample_rate_ > 0
      ? static_cast<float>(ev.getRawBus().numberOfFrames()) / static_cast<float>(sample_rate_)
      : 0.0f;
  if (meter_sink_) meter_sink_->levels(channel_loudness, meter_label, block_duration_seconds);
  if (spectrum_sink_) spectrum_sink_->flush();
  if (dirac_sink_) dirac_sink_->flush();

  // The FFT reads a fresh solo decode of the *active* buffer's own
  // raw_bus, not ev.getMaster() (the true combined signal actually
  // played) - see AudioBlockEvent.h's own comment on why every scope has
  // to agree on showing one single buffer, never a cross-buffer mix.
  // decode_mixer_ is rebuilt only when the live mixer type/legacy-binaural
  // setting has actually changed since the last block, never
  // unconditionally every block (see its own comment on Visualization
  // Thread.h).
  if (!decode_mixer_ || decode_mixer_type_ != controller_->getMixerType() || decode_mixer_legacy_binaural_ != controller_->getUseLegacyBinaural()) {
    decode_mixer_type_ = controller_->getMixerType();
    decode_mixer_legacy_binaural_ = controller_->getUseLegacyBinaural();
    decode_mixer_ = createMixer(controller_->getChannelConfiguration(), decode_mixer_type_, decode_mixer_legacy_binaural_, controller_->getHrtf());
    // Before the limiter, as the meter and DirAC are: how far a mix is over full scale is for the scopes to show.
    decode_mixer_->setOutputBounded(false);
  }
  // With nothing on the bus the analyzers only have to be fed zeros until
  // they hold zeros themselves (and have said so); after that there is
  // nothing left to compute.
  if (silent && spectrum_.atRest() && dirac_zero_sent_) {
    if (waveform_sink_) {
      mono_.assign(static_cast<size_t>(ev.getRawBus().numberOfFrames()), 0.0f);
      waveform_sink_->samples(mono_, sample_rate_);
    }
    return;
  }
  if (!silent) dirac_zero_sent_ = false;

  decode_mixer_->reset();
  decode_mixer_->accumulate(ev.getRawBus());
  auto active_master = decode_mixer_->encode();

  // The same signal as the spectrum's: decoded, both sides together.
  if (waveform_sink_) {
    const float * left = active_master.getChannelData(0), * right = active_master.getChannelData(1);
    mono_.resize(static_cast<size_t>(active_master.numberOfFrames()));
    for (size_t i = 0; i < mono_.size(); i++) mono_[i] = 0.5f * (left[i] + right[i]);
    waveform_sink_->samples(mono_, sample_rate_);
  }

  if (spectrum_.addData(active_master)) {
    spectrum_.reset();
    if (spectrum_sink_) spectrum_sink_->fft(spectrum_.calculateFFT(), spectrum_.binHz());
  }

  dirac_->process(ev.getRawBus());
  // Deliver the DirAC grid for every analysis frame. Diffed against a
  // saved frame count, not a fixed "did process() just fire" flag, so a
  // single process() call that internally advances several frames at once
  // (a large or backlogged AudioBlockEvent) still gets caught correctly.
  if (dirac_->getAnalysisFrameCount() - dirac_last_pushed_frame_ >= 1) {
    dirac_last_pushed_frame_ = dirac_->getAnalysisFrameCount();
    array<float, DiracAnalyzer::kNumBands> diffuse_energy {};
    for (int b = 0; b < DiracAnalyzer::kNumBands; b++) diffuse_energy[static_cast<size_t>(b)] = dirac_->getDiffuseEnergy(b);

    if (dirac_sink_) dirac_sink_->grid(dirac_->getGrid(), diffuse_energy);
    dirac_zero_sent_ = dirac_->atRest();
  }
}

void
VisualizationThread::run() {
  auto & queue = controller_->getVisualizationQueue();

  while (!terminate_) {
    if (queue.wait(1000)) {
      auto event = queue.pop();
      handleAudioBlockEvent(*event);
      while (queue.hasEvents()) {
        auto event2 = queue.pop();
        handleAudioBlockEvent(*event2);
      }
    }
  }
}
