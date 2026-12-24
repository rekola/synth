#include "TestFramework.h"

#include "PlainSong.h"
#include "../src/Controller.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <string_view>

int g_test_failures = 0;
int g_test_checks = 0;

int main(int argc, char * argv[]) {
  // The tests that start from a new song are written for a plain piano track and a percussion track.
  Controller::new_song_content = fillPlainSong;
  int failed_tests = 0;
  // An optional first argument runs only the tests whose name contains it.
  std::string filter = argc > 1 ? argv[1] : "";
  // An optional second argument "K/N" runs part K of N (every N-th test from K), so a slow run can be split into
  // files that are run, and lost, one at a time.
  size_t part = 0, parts = 1;
  if (argc > 2) {
    const std::string_view spec = argv[2];
    const size_t slash = spec.find('/');
    if (slash == std::string_view::npos) return 2;
    if (std::from_chars(spec.data(), spec.data() + slash, part).ec != std::errc() || std::from_chars(spec.data() + slash + 1, spec.data() + spec.size(), parts).ec != std::errc()) return 2;
  }
  if (parts == 0 || part >= parts) return 2;
  size_t index = 0;
  // SYNTH_TEST_TIMES=1: each test's wall time and the slowest at the end, on stderr (stdout stays as it is).
  const bool times = std::getenv("SYNTH_TEST_TIMES") != nullptr;
  std::vector<std::pair<long long, std::string>> durations;

  for (auto & tc : testRegistry()) {
    if (index++ % parts != part) continue;
    if (!filter.empty() && tc.name.find(filter) == std::string::npos) continue;
    int before = g_test_failures;
    std::printf("--- %s ---\n", tc.name.c_str());
    const auto started = std::chrono::steady_clock::now();
    tc.fn();
    if (times) {
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
      durations.emplace_back(ms, tc.name);
      std::fprintf(stderr, "TIME %lld ms %s\n", static_cast<long long>(ms), tc.name.c_str());
    }
    bool ok = g_test_failures == before;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", tc.name.c_str());
    if (!ok) failed_tests++;
  }

  if (times) {
    std::sort(durations.begin(), durations.end(), [](const auto & a, const auto & b) { return a.first > b.first; });
    long long total = 0;
    for (const auto & d : durations) total += d.first;
    std::fprintf(stderr, "\nSlowest tests (of %lld ms in all):\n", total);
    for (size_t i = 0; i < durations.size() && i < 10; i++) std::fprintf(stderr, "  %7lld ms  %s\n", durations[i].first, durations[i].second.c_str());
  }
  std::printf("\n%d checks, %d/%zu tests failed\n", g_test_checks, failed_tests, testRegistry().size());
  return failed_tests == 0 ? 0 : 1;
}
