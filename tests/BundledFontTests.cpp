#include "TestFramework.h"

#include "../src/ui/BundledFonts.h"

#include <cellui/CellRasterizer.h>
#include <cellui/Image.h>

#include <string>
#include <vector>

#ifndef _WIN32

namespace {

// One cell of `text`, as a window draws it.
std::vector<uint32_t>
drawn(cellui::CellRasterizer & rasterizer, const std::string & text) {
  cellui::CellBuffer cells(1, 1);
  cellui::CellBuffer::Cell cell;
  cell.text = text;
  cell.fg = cellui::Color(255, 255, 255);
  cells.put(0, 0, cell);
  return rasterizer.render(cells, {}, 0, 0, 1, 1, 40, 20, 1, cellui::Color(255, 255, 255), cellui::Color(0, 0, 0)).pixels;
}

} // namespace

// With a fontconfig configuration that has no other font with these, this says the shipped file has them all.
TEST(bundled_font_draws_every_musical_symbol) {
  CHECK(bundled_fonts::add(TESTS_FONT_FILE));
  auto rasterizer = cellui::canvasRasterizer();
  CHECK(rasterizer != nullptr);
  const auto blank = drawn(*rasterizer, " ");
  const auto missing = drawn(*rasterizer, "\U0010FFFD"); // a private use character no font has
  for (const char * symbol : {"\u266D", "\u266E", "\u266F", "\U0001D12A", "\U0001D12B", "\U0001D12C", "\U0001D12D",
                              "\U0001D130", "\U0001D131", "\U0001D132", "\U0001D133"}) {
    const auto pixels = drawn(*rasterizer, symbol);
    CHECK(pixels != blank);
    CHECK(pixels != missing);
  }
}

#endif
