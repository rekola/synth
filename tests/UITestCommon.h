#pragma once

#include <cctype>
#include <string>
#include <vector>

#ifndef TESTS_FIXTURES_DIR
#define TESTS_FIXTURES_DIR "."
#endif
#ifndef TESTS_SCRATCH_DIR
#define TESTS_SCRATCH_DIR "."
#endif

namespace terminal_ui_test {

inline std::string fixture(const char * name) { return std::string(TESTS_FIXTURES_DIR) + "/" + name; }
// A song from the repository's songs/ directory.
inline std::string repoSong(const char * name) { return std::string(TESTS_FIXTURES_DIR) + "/../../songs/" + name; }

// The pattern editor's visible row numbers, from the heading down.
template <class Screen>
std::vector<int> patternRows(const Screen & f) {
  std::vector<int> numbers;
  auto lines = f.lines();
  size_t heading = 0;
  while (heading < lines.size() && lines[heading].find("\xE2\x96\x8C\xE2\x97\x82 T0") == std::string::npos) heading++;
  for (size_t i = heading + 2; i < lines.size(); i++) {
    const std::string & line = lines[i];
    if (line.size() < 5 || line[0] != ' ' || !isxdigit(static_cast<unsigned char>(line[1])) ||
        !isxdigit(static_cast<unsigned char>(line[2])) || line.compare(3, 4, " \xE2\x94\x82") != 0) break;
    numbers.push_back(std::stoi(line.substr(1, 2), nullptr, 16));
  }
  return numbers;
}

} // namespace terminal_ui_test
