#ifndef _NOTETEXT_H_
#define _NOTETEXT_H_

#include "StyleProvider.h"

#include <cellui/StyledText.h>
#include <string>
#include <string_view>

// The hue of a comma arrow (alone or in a sharp or flat), null for any other glyph.
inline const cellui::Color * commaHue(std::string_view glyph, const StyleProvider & styles) {
  for (auto up : {"↑", "\U0001D130", "\U0001D12C"})
    if (glyph == up) return &styles.comma_up_color;
  for (auto down : {"↓", "\U0001D131", "\U0001D12D"})
    if (glyph == down) return &styles.comma_down_color;
  return nullptr;
}

// Text that names notes (a note's name, a chord's) as the pattern editor shows
// them: in the theme's emphasis, a comma arrow in its own hue.
inline cellui::StyledLine styledNoteText(const std::string & text, const StyleProvider & styles) {
  cellui::StyledLine line;
  std::string run;
  auto flush = [&] {
    if (!run.empty()) line.add(std::move(run), cellui::TextRole::EMPHASIS);
    run.clear();
  };
  for (size_t at = 0; at < text.size();) {
    size_t n = 1;
    while (at + n < text.size() && (static_cast<unsigned char>(text[at + n]) & 0xC0) == 0x80) n++;
    std::string piece = text.substr(at, n);
    if (auto hue = commaHue(piece, styles)) {
      flush();
      line.add(std::move(piece), cellui::TextRole::EMPHASIS, *hue);
    } else {
      run += piece;
    }
    at += n;
  }
  flush();
  return line;
}

#endif
