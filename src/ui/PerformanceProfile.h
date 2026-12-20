#pragma once

#include <cellui/RenderingBudget.h>

enum class ScopeMode { CONTINUOUS, HOVER, PAUSED };

// DAW-specific quality choices. No display rate or cadence divisor is
// involved: even at a slow cadence the full-quality scopes stay live.
struct PerformanceProfile {
  cellui::QualityBudget quality;
  ScopeMode scopes = ScopeMode::CONTINUOUS;
  bool cell_meters = false;
  bool page_scroll = false;
};

inline PerformanceProfile profileFor(cellui::QualityBudget quality) {
  const auto scopes = !quality.hover_previews ? ScopeMode::PAUSED :
                      quality.level == cellui::QualityLevel::FULL ? ScopeMode::CONTINUOUS : ScopeMode::HOVER;
  return {quality, scopes, quality.picture_quality != cellui::PictureQuality::FULL,
          quality.level >= cellui::QualityLevel::LOW};
}

inline bool scopeRuns(ScopeMode mode, bool hovered) {
  return mode == ScopeMode::CONTINUOUS || (mode == ScopeMode::HOVER && hovered);
}
