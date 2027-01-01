#include "BundledFonts.h"

#include "../util/Paths.h"

#include <cellui/ApplicationFonts.h>

#include <initializer_list>
#include <system_error>

namespace bundled_fonts {

std::filesystem::path
find() {
  auto exe = paths::executableDir();
  if (exe.empty()) return {};
  for (const auto & dir : {exe / "share" / "synth" / "fonts", exe / SYNTH_FONTS_FROM_BINDIR}) {
    auto file = dir / "NotoMusic-Regular.ttf";
    std::error_code ec;
    if (std::filesystem::is_regular_file(file, ec)) return file.lexically_normal();
  }
  return {};
}

bool
add(const std::filesystem::path & file) {
  if (file.empty()) return false;
  // Every musical symbol of the note names (model/Gamut.h). Not the arrows, which stay with the text's font.
  auto name = file.u8string();
  return cellui::addApplicationFont({name.begin(), name.end()},
                                    {{0x266D, 0x266F}, {0x1D12A, 0x1D12D}, {0x1D130, 0x1D133}},
                                    cellui::GlyphPlacement::CENTERED);
}

} // namespace bundled_fonts
