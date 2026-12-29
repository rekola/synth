#pragma once

#include <cellui/RenderingBudget.h>

#include <chrono>

enum class ScopeMode { CONTINUOUS, HOVER, PAUSED };

// DAW-specific quality choices. No display rate or cadence divisor is
// involved: even at a slow cadence the full-quality scopes stay live.
struct PerformanceProfile {
  cellui::QualityBudget quality;
  ScopeMode scopes = ScopeMode::CONTINUOUS;
  std::chrono::milliseconds scope_period{0};
  // Accumulate readings per presentation rather than animate ballistics.
  bool direct_meters = false;
  bool page_scroll = false;
};

inline PerformanceProfile profileFor(cellui::QualityBudget quality) {
  const auto scopes = quality.level == cellui::QualityLevel::MINIMAL ? ScopeMode::PAUSED :
                      quality.level == cellui::QualityLevel::LOW ? ScopeMode::HOVER : ScopeMode::CONTINUOUS;
  // Slow the analysis display before taking a monitoring instrument away.
  const auto period = std::chrono::milliseconds(quality.level >= cellui::QualityLevel::REDUCED ? 40 : 0);
  // Meter ballistics are inexpensive and are part of the monitoring instrument,
  // not a rendering-quality feature. Keep the same meter behavior at every tier.
  return {quality, scopes, period, false, quality.level >= cellui::QualityLevel::LOW};
}

inline bool scopeRuns(ScopeMode mode, bool hovered) {
  return mode == ScopeMode::CONTINUOUS || (mode == ScopeMode::HOVER && hovered);
}
