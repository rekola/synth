#include "TestFramework.h"

#include "../src/ui/MeterSlotSink.h"
#include "../src/ui/HeatmapSlotSink.h"
#include "../src/ui/SpectrumSlotSink.h"
#include "../src/ui/WaveformSlotSink.h"
#include "../src/ui/WaveformCurve.h"

#include <cellui/SurfacePlane.h>

#include <cmath>

using namespace cellui;

TEST(scope_slots_publish_graphics_instead_of_rasterized_pictures) {
  StyleProvider styles;
  CellBuffer cells(12, 30);
  SurfacePlane root(cells, styles);
  root.setCellPixelSize(16, 8);
  ImageSlot meter_slot(root, 0, 0, 2, 8);
  ImageSlot spectrum_slot(root, 3, 0, 2, 8);
  ImageSlot waveform_slot(root, 6, 0, 2, 8);
  for (auto * slot : {&meter_slot, &spectrum_slot, &waveform_slot}) slot->setAllowed(true);
  root.refresh();

  MeterSlotSink meter(meter_slot.writer());
  SpectrumSlotSink spectrum(spectrum_slot.writer(OptionalFeature::PREVIEWS));
  WaveformSlotSink waveform(waveform_slot.writer(OptionalFeature::PREVIEWS), {}, {});
  meter.setLive(true);
  meter.setDirect(true);
  spectrum.setLive(true);
  waveform.setLive(true);
  meter.levels({0.7f, 0.2f}, "dB", 0.01f);
  std::vector<float> db(256, -60.0f);
  db[12] = -6.0f;
  spectrum.fft(db, 100.0f);
  constexpr int rate = 48000;
  std::vector<float> samples(waveform_curve::historySize(rate));
  for (size_t i = 0; i < samples.size(); ++i) samples[i] = 0.5f * std::sin(static_cast<float>(i) * 0.06f);
  waveform.samples(samples, rate);

  CHECK(meter.drawn() == 1 && spectrum.drawn() == 1 && waveform.drawn() == 1);
  size_t recordings = 0, traces = 0, optional = 0;
  for (const auto & node : root.sceneOwner().describe()) {
    CHECK(!std::holds_alternative<std::shared_ptr<const Image>>(node.content));
    if (const auto * content = std::get_if<scene::GraphicsContent>(&node.content)) {
      ++recordings;
      if (content->optional_feature == OptionalFeature::PREVIEWS) ++optional;
      CHECK(content->recording);
      if (!content->recording) continue;
      const auto & commands = content->recording->commands();
      if (commands.size() == 1 && std::holds_alternative<graphics::PlainTrace>(commands.front())) ++traces;
    }
  }
  CHECK(recordings == 3 && traces == 2 && optional == 2);
  CHECK(root.images().empty());
  for (auto * slot : {&meter_slot, &spectrum_slot, &waveform_slot}) {
    CHECK(slot->published() == 1 && slot->loads() == 0);
  }
  root.refresh();
  CHECK(root.images().size() == 3);
  for (const auto & placed : root.images()) {
    CHECK(placed.image->width == 64 && placed.image->height == 32);
    CHECK(placed.row == 0 ? !placed.image->optional_feature : placed.image->optional_feature == OptionalFeature::PREVIEWS);
  }
  for (auto * slot : {&meter_slot, &spectrum_slot, &waveform_slot}) CHECK(slot->loads() == 1);
}


TEST(heatmap_slot_publishes_only_analysis_resolution_pixels_and_text_commands) {
  StyleProvider styles;
  CellBuffer cells(24, 72);
  SurfacePlane root(cells, styles);
  root.setCellPixelSize(16, 8);
  ImageSlot slot(root, 0, 0, 12, 72);
  slot.setAllowed(true);
  root.setHdrPictures(true);
  root.refresh();
  HeatmapSlotSink sink(slot.writer(OptionalFeature::PREVIEWS));
  sink.setLive(true);
  std::array<float, DiracAnalyzer::kGridSize> grid{};
  grid[100] = 50.0f;
  sink.grid(grid, {});
  CHECK(sink.drawn() == 1 && slot.published() == 1 && slot.loads() == 0);
  CHECK(sink.lastGridBytes() == static_cast<size_t>(DiracAnalyzer::kGridSize) * 4 * sizeof(float));
  bool found = false;
  for (const auto & node : root.sceneOwner().describe()) {
    if (const auto * content = std::get_if<scene::GraphicsContent>(&node.content)) {
      found = true;
      CHECK(content->optional_feature == OptionalFeature::PREVIEWS);
      const auto & commands = content->recording->commands();
      CHECK(commands.size() == 5);
      if (commands.empty()) continue;
      const auto * image = std::get_if<graphics::DrawImage>(&commands.front());
      CHECK(image && !image->smoothing);
      if (image) {
        CHECK(image->image.width == DiracAnalyzer::kAzimuthBins && image->image.height == DiracAnalyzer::kElevationBins);
        CHECK(image->image.hdr.size() == static_cast<size_t>(DiracAnalyzer::kGridSize) * 4);
      }
      for (size_t i = 1; i < commands.size(); ++i) CHECK(std::holds_alternative<graphics::FillText>(commands[i]));
    }
  }
  CHECK(found && root.images().empty());
  root.refresh();
  CHECK(slot.loads() == 1 && root.images().size() == 1);
  if (root.images().size() != 1) return;
  const auto & image = *root.images().front().image;
  CHECK(image.width == 576 && image.height == 192 && image.isHdr());
  CHECK(image.optional_feature == OptionalFeature::PREVIEWS);
}

TEST(heatmap_cell_slot_publishes_the_same_graphics_as_the_picture_slot) {
  StyleProvider styles;
  SurfacePlane terminal(12, 72, styles);
  SurfacePlane window(12, 72, styles);
  window.setCellPixelSize(graphics::kReferenceCellHeight, graphics::kReferenceCellWidth);
  CellSlot cell_slot(terminal, 0, 0, 12, 72);
  ImageSlot image_slot(window, 0, 0, 12, 72);
  cell_slot.setAllowed(true);
  image_slot.setAllowed(true);
  terminal.flushScene();
  window.flushScene();
  HeatmapSlotSink cell_sink({}, cell_slot.writer());
  HeatmapSlotSink image_sink(image_slot.writer());
  cell_sink.setLive(true);
  image_sink.setLive(true);
  std::array<float, DiracAnalyzer::kGridSize> data{};
  data[100] = 50;
  cell_sink.grid(data, {});
  image_sink.grid(data, {});
  CHECK(cell_sink.drawn() == 1 && image_sink.drawn() == 1);
  auto recording = [](SurfacePlane & root) -> std::shared_ptr<const Graphics> {
    for (const auto & node : root.sceneOwner().describe())
      if (const auto * graphics = std::get_if<scene::GraphicsContent>(&node.content)) return graphics->recording;
    return {};
  };
  auto cell = recording(terminal), image = recording(window);
  CHECK(cell && image && *cell == *image);
  CHECK(cell_sink.lastGridBytes() == image_sink.lastGridBytes());
}
