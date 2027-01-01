#ifndef _BUNDLEDFONTS_H_
#define _BUNDLEDFONTS_H_

#include <filesystem>

// The font synth ships for the musical symbols of note names, which few installed fonts have. It reaches the window
// UIs and their pictures; a terminal draws its cells with its own font.
namespace bundled_fonts {

// The font file of a running program, empty if it is not where it was built or installed.
std::filesystem::path find();

// Gives cellui the font at `file` for the symbols it is shipped for. Call before the display is opened.
bool add(const std::filesystem::path & file);

inline bool add() { return add(find()); }

} // namespace bundled_fonts

#endif
