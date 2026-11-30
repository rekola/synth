#ifndef _SOFAFILERESOLVER_H_
#define _SOFAFILERESOLVER_H_

#include "../util/Paths.h"

#include <fmt/core.h>

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// Mirrors findDefaultSoundFont() in Controller.cpp: project-local override
// first, then well-known directories - including /usr/share/libmysofa,
// where Ubuntu's libmysofa1 package itself ships real SOFA files
// (default.sofa, MIT_KEMAR_normal_pinna.sofa), so binaural decoding works
// out of the box on Ubuntu without needing to source a SOFA file
// separately. Shared by every decoder that needs a SOFA file (currently
// AmbisonicBinauralMixer and AmbisonicMagLSDecoder) so the resolution
// order can't drift apart into two independently-maintained copies.
inline std::string findDefaultSofaFile() {
  namespace fs = std::filesystem;
  std::error_code ec;

  for (auto & entry : fs::directory_iterator("data", ec)) {
    if (entry.path().extension() == ".sofa") return entry.path().string();
  }

  std::vector<fs::path> dirs;
  auto user = paths::userDataDir();
  if (!user.empty()) dirs.push_back(user / "sofa");
  dirs.push_back(paths::installDataDir() / "libmysofa");
  dirs.push_back(paths::installDataDir() / "sofa");

  const char * preferred[] = {
    "default.sofa",
    "MIT_KEMAR_normal_pinna.sofa",
  };
  for (auto name : preferred) {
    for (auto & dir : dirs) {
      auto p = dir / name;
      if (fs::is_regular_file(p, ec)) return p.string();
    }
  }

  fs::path best;
  uintmax_t best_size = 0;
  for (auto & dir : dirs) {
    for (auto & entry : fs::directory_iterator(dir, ec)) {
      if (entry.path().extension() != ".sofa") continue;
      auto size = fs::file_size(entry.path(), ec);
      if (!ec && size > best_size) {
        best_size = size;
        best = entry.path();
      }
    }
  }
  return best.string();
}

// Says which SOFA file a kind of decoder uses ("MagLS binaural"), once for each file and kind: the audio thread and the
// visualization thread each make a decoder, and the line is for the person, not for each of them.
inline void announceSofaFile(const std::string & path, const char * kind) {
  static std::mutex mutex;
  static std::set<std::string> announced;
  std::lock_guard<std::mutex> lock(mutex);
  if (announced.insert(std::string(kind) + '\n' + path).second) fmt::print(stderr, "Using SOFA file {} for {} decoding\n", path, kind);
}

#endif
